#include "tfm_ui_text.h"
#include "tfm_bloom.h"
#include "tfm_filter_widget.h"
#include "tfm_processing.h"
#include "tfm_bloom_gpu.h"
#include "bloom_algorithm.h"
#include "bloom_float.h"

#include <algorithm>
#include <QImage>
#include <QLabel>
#include <QScrollArea>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QPixmap>
#include <QFormLayout>
#include <QHBoxLayout>
#include <filter/kis_filter_category_ids.h>
#include <filter/kis_filter_configuration.h>
#include <kis_paint_device.h>
#include <kis_painter.h>
#include <KisGlobalResourcesInterface.h>
#include <KoUpdater.h>
#include <klocalizedstring.h>

namespace {
int radiusFor(const KisFilterConfigurationSP &c) { return tfm::bloom::boundedRadius(int(c ? c->getDouble("radius", 12) : 12)); }
bool diffusionEnabled(const KisFilterConfigurationSP &c) { return c && c->getDouble("diffusion", 0.0) >= 0.5; }

class BloomWidget final : public TfmFilterWidget
{
public:
    BloomWidget(const QString &id, QWidget *parent, KisPaintDeviceSP device)
        : TfmFilterWidget(id, {
            {"threshold", i18n("Threshold"), 0, 1, .7, .01, 2},
            {"radius", i18n("Radius"), 1, 64, 12, 1, 0},
            {"strength", i18n("Strength"), 0, 2, .65, .01, 2},
            {"softness", i18n("Softness"), 0, 1, 0, .01, 2},
            {"warmth", tfm::uiText(i18n("Lens warmth"), "镜片暖度"), 0, 1, 0, .01, 2}
        }, parent)
    {
        auto *form = static_cast<QFormLayout *>(layout());
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        auto *switches = new QHBoxLayout;
        m_enabled = new QCheckBox(tfm::uiText(i18n("Enable bloom"), "启用光晕"), this);
        m_diffusion = new QCheckBox(tfm::uiText(i18n("Diffusion"), "扩散"), this);
        for (auto *box : {m_enabled, m_diffusion}) {
            box->setChecked(true);
            switches->addWidget(box);
            connect(box, &QCheckBox::clicked, this, [this] {
                updateControls();
                emit sigConfigurationItemChanged();
            });
        }
        form->insertRow(0, switches);
        if (device) {
            m_preview = new QLabel(this);
            m_preview->setObjectName("tfm_bloom_quick_view");
            m_preview->setAlignment(Qt::AlignCenter);
            m_preview->hide();
            m_mode = new QComboBox(this);
            m_mode->setObjectName("tfm_bloom_quick_mode");
            m_mode->addItems({tfm::uiText(i18n("Off"), "关闭"), tfm::uiText(i18n("Composite"), "合成"), tfm::uiText(i18n("Highlights"), "高光"), tfm::uiText(i18n("Glow only"), "仅光晕")});
            form->addRow(tfm::uiText(i18n("Quick preview"), "快速预览"), m_mode);
            form->addRow(m_preview);
            m_refresh.setInterval(32);
            m_refresh.setSingleShot(true);
            connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this,device](int mode) {
                m_preview->setVisible(mode != 0);
                if (!mode) { m_refresh.stop(); m_source = {}; return; }
                if (m_source.isNull()) {
                    const QRect bounds = device->exactBounds();
                    if (bounds.isEmpty()) return;
                    QSize size = bounds.size();
                    if (size.width()>256 || size.height()>160) size.scale(256,160,Qt::KeepAspectRatio);
                    size = size.expandedTo(QSize(1,1));
                    auto thumb = device->createThumbnailDevice(size.width(), size.height(), bounds);
                    if (!thumb) return;
                    m_source = tfm::readImage(thumb, QRect(QPoint(),size));
                    m_scale = double(size.width()) / bounds.width();
                }
                updatePreview();
                QTimer::singleShot(0, this, [this] {
                    if (!m_preview->isVisible()) return;
                    for (auto *p = parentWidget(); p; p = p->parentWidget()) {
                        if (auto *area = qobject_cast<QScrollArea *>(p)) {
                            area->ensureWidgetVisible(m_preview, 0, 4);
                            break;
                        }
                    }
                });
            });
            connect(&m_refresh, &QTimer::timeout, this, [this]{ updatePreview(); });
            connect(this, &KisConfigWidget::sigConfigurationItemChanged, this, [this]{
                if (m_mode->currentIndex() && !m_refresh.isActive()) m_refresh.start();
            });
        }
    }

    KisPropertiesConfigurationSP configuration() const override
    {
        auto c = TfmFilterWidget::configuration();
        c->setProperty("bloom_enabled", m_enabled->isChecked());
        c->setProperty("diffusion", m_diffusion->isChecked() ? 1. : 0.);
        return c;
    }

    void setConfiguration(const KisPropertiesConfigurationSP c) override
    {
        if (!c) return;
        TfmFilterWidget::setConfiguration(c);
        m_enabled->setChecked(c->getBool("bloom_enabled", true));
        m_diffusion->setChecked(c->getDouble("diffusion", 0.) >= .5);
        updateControls();
    }

private:
    QLabel *m_preview = nullptr;
    QComboBox *m_mode = nullptr;
    QTimer m_refresh;
    QImage m_source;
    double m_scale = 1.;
    void updatePreview() {
        if (!m_mode || !m_mode->currentIndex() || m_source.isNull()) return;
        const auto value = [this](const char *key) { return parameterBox(key)->value(); };
        auto out = m_source.convertToFormat(QImage::Format_ARGB32);
        if (m_enabled->isChecked() && m_diffusion->isChecked()) {
            const double threshold = value("threshold"), softness = value("softness");
            const int mode = m_mode->currentIndex();
            if (mode != 2)
                out = tfm::bloom::diffuse(out, threshold, qMax(1,qRound(value("radius")*m_scale)),
                                          value("strength"), softness, mode == 3 ? 0. : value("warmth"));
            if (mode != 1) {
                for (int y=0; y<out.height(); ++y) for (int x=0; x<out.width(); ++x) {
                    const QRgb p=m_source.pixel(x,y), q=out.pixel(x,y);
                    const double lum=(.2126*qRed(p)+.7152*qGreen(p)+.0722*qBlue(p))/255.;
                    const double k=tfm::bloom::highlight(lum,threshold,softness)/std::max(.001,1.-threshold)*qAlpha(p)/255.;
                    const auto channel=[&](int a,int b){ return std::clamp(mode==2 ? qRound(a*k) : b-a,0,255); };
                    out.setPixel(x,y,qRgb(channel(qRed(p),qRed(q)),channel(qGreen(p),qGreen(q)),channel(qBlue(p),qBlue(q))));
                }
            }
        }
        m_preview->setPixmap(QPixmap::fromImage(out));
    }
    void updateControls()
    {
        const bool on = m_enabled->isChecked();
        m_diffusion->setEnabled(on);
        if (m_mode) { m_mode->setEnabled(on && m_diffusion->isChecked()); updatePreview(); }
        for (const auto key : {"threshold", "radius", "strength"}) setParameterEnabled(key, on);
        setParameterEnabled("softness", on && m_diffusion->isChecked());
        setParameterEnabled("warmth", on && m_diffusion->isChecked());
    }
    QCheckBox *m_enabled;
    QCheckBox *m_diffusion;
};
}
KisFilterBloom::KisFilterBloom() : KisFilter(id(), FiltersCategoryArtisticId, i18n("&Bloom...")) { setSupportsAdjustmentLayers(true); setColorSpaceIndependence(FULLY_INDEPENDENT); }
KisFilterConfigurationSP KisFilterBloom::defaultConfiguration(KisResourcesInterfaceSP r) const { auto c=factoryConfiguration(r);tfm::applyBuiltinDefaults(id().id(), c);
    tfm::applyFilterDefaults(id().id(), c); return c; }
QRect KisFilterBloom::neededRect(const QRect &r,const KisFilterConfigurationSP c,int)const { const int margin=diffusionEnabled(c)?tfm::bloom::halo(radiusFor(c)):radiusFor(c); return r.adjusted(-margin,-margin,margin,margin); }
QRect KisFilterBloom::changedRect(const QRect &r,const KisFilterConfigurationSP c,int l)const{return neededRect(r,c,l);}
KisConfigWidget *KisFilterBloom::createConfigurationWidget(QWidget *p, const KisPaintDeviceSP device, bool) const
{
    return new BloomWidget(id().id(), p, device);
}
void KisFilterBloom::processImpl(KisPaintDeviceSP d,const QRect &rect,const KisFilterConfigurationSP c,KoUpdater *u)const
{
    if(rect.isEmpty() || !d || (u && u->interrupted()))return;
    if (c && !c->getBool("bloom_enabled", true)) return;
    const double threshold=c?c->getDouble("threshold",.7):.7;
    const int radius=radiusFor(c);
    const double strength=c?c->getDouble("strength",.65):.65;
    if(strength<=0.0) { if(u) u->setProgress(100); return; }
    const bool diffusion=diffusionEnabled(c);
    const double warmth = c ? c->getDouble("warmth", 0.) : 0.;
    const int margin=diffusion?tfm::bloom::halo(radius):radius;
    QRect read=rect.adjusted(-margin,-margin,margin,margin);
    if(!diffusion) { read=read.intersected(d->exactBounds()); if(read.isEmpty())read=rect; }
    const bool floating = tfm::requiresFloatProcessing(d);
    if(!diffusion && floating) {
        QRect frame=d->defaultBounds()->bounds();
        if(frame.isEmpty()) frame=d->extent();
        if(frame.isEmpty()) frame=rect;
        // Include transparent output pixels even when exactBounds excludes
        // them. A partial crop must not turn a full apply into a silent no-op.
        read=rect.adjusted(-margin,-margin,margin,margin).intersected(frame).united(rect);
    }
    // Neighbouring chunks may already have written into d in this transaction.
    // Read its transaction baseline; without a transaction Krita uses current data.
    KisPaintDeviceSP input = new KisPaintDevice(d->colorSpace());
    input->prepareClone(d);
    KisPainter::copyAreaOptimizedOldData(read.topLeft(), d, input, read);
    const qint64 pixels = qint64(read.width()) * read.height();
    // Choose once per canvas size so adjacent tiles follow the same policy.
    const QRect canvas = d->defaultBounds()->bounds();
    const auto framePixels = canvas.isEmpty() ? pixels : qint64(canvas.width()) * canvas.height();
    const bool autoCpu = diffusion && !tfm::legacyChannels(c) && tfm::preferCpuDiffusion(framePixels, !floating);
    const bool useGpu = !autoCpu && tfm::gpuRequested(id().id(), pixels);
    const QString cpuReason = autoCpu ? QStringLiteral("Auto: CPU preferred for Bloom diffusion")
                                      : QStringLiteral("CPU selected");
    if(floating) {
        const auto source=tfm::readEncodedImage(input,read);
        if(source.isNull()) return;
        const double softness = c ? c->getDouble("softness",0.0) : 0.0;
        QString reason = cpuReason;
        if (useGpu) {
            tfm::EncodedRgbaImage gpuOutput;
            QString gpuDevice;
            const bool ok = diffusion
                ? tfm_bloom_gpu::renderDiffuseFloat(source, threshold, radius, strength, softness, warmth,
                                                    gpuOutput, reason, gpuDevice, [u] { return u && u->interrupted(); })
                : tfm_bloom_gpu::renderLegacyFloat(source, QRect(), threshold, radius, strength,
                                                   gpuOutput, reason, gpuDevice, [u] { return u && u->interrupted(); });
            if (ok) {
                if(u && u->interrupted()) return;
                const auto cropped = gpuOutput.copy(QRect(rect.topLeft() - read.topLeft(), rect.size()));
                const bool written = tfm::writeEncodedImage(d, cropped, rect);
                tfm::reportBackend(id().id(), QStringLiteral("gpu"), written ? QString() : QStringLiteral("Float output conversion failed; pixels unchanged"), gpuDevice);
                if(written && u) u->setProgress(100);
                return;
            }
            if(u && u->interrupted()) return;
        }
        const auto output=tfm::bloom::renderFloat(source,threshold,radius,strength,softness,diffusion,u,warmth);
        if(output.isNull() || (u && u->interrupted())) return;
        const auto cropped=output.copy(QRect(rect.topLeft()-read.topLeft(),rect.size()));
        const bool written=tfm::writeEncodedImage(d,cropped,rect);
        tfm::reportBackend(id().id(),QStringLiteral("cpu"),written
            ? reason
            : QStringLiteral("Float output conversion failed; pixels unchanged"));
        if(written && u) u->setProgress(100);
        return;
    }
    const QImage source=tfm::readImage(input,read, tfm::legacyChannels(c));
    if(source.isNull())return;
    QImage out;
    const QRect localOutput(rect.topLeft() - read.topLeft(), rect.size());
    if (diffusion) {
        const double softness = c ? c->getDouble("softness",0.0) : 0.0;
        if (useGpu) {
            QString reason;
            QString gpuDevice;
            if (tfm_bloom_gpu::renderDiffuse(source, threshold, radius, strength, softness, warmth,
                                             out, reason, gpuDevice, [u] { return u && u->interrupted(); })) {
                if(u && u->interrupted()) return;
                tfm::reportBackend(id().id(), QStringLiteral("gpu"), QString(), gpuDevice);
                tfm::writeImage(d, out.copy(localOutput), rect, tfm::legacyChannels(c));
                if (u) u->setProgress(100);
                return;
            }
            if(u && u->interrupted()) return;
            tfm::reportBackend(id().id(), QStringLiteral("cpu"), reason);
        } else {
            tfm::reportBackend(id().id(), QStringLiteral("cpu"), cpuReason);
        }
        out=tfm::bloom::diffuse(source,threshold,radius,strength,softness,warmth,tfm::legacyChannels(c),
                                 [u] { return u && u->interrupted(); });
        if (out.isNull()) return;
    } else {
        if (useGpu) {
            QImage gpuOutput;
            QString reason;
            QString gpuDevice;
            if (tfm_bloom_gpu::renderLegacy(source, localOutput, threshold, radius, strength,
                                             gpuOutput, reason, gpuDevice, [u] { return u && u->interrupted(); })) {
                if(u && u->interrupted()) return;
                tfm::reportBackend(id().id(), QStringLiteral("gpu"), QString(), gpuDevice);
                tfm::writeImage(d, gpuOutput, rect, tfm::legacyChannels(c));
                if (u) u->setProgress(100);
                return;
            }
            if(u && u->interrupted()) return;
            tfm::reportBackend(id().id(), QStringLiteral("cpu"), reason);
        } else {
            tfm::reportBackend(id().id(), QStringLiteral("cpu"), cpuReason);
        }
        out=source.copy();
        tfm::parallelRows(source.height(),[&](int y0,int y1){tfm::bloom::legacyBand(source,out,y0,y1,threshold,radius,strength);});
    }
    if(u && u->interrupted()) return;
    tfm::writeImage(d,out.copy(localOutput),rect, tfm::legacyChannels(c));
    if(u)u->setProgress(100);
}
