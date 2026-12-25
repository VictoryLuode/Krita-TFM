#include "tfm_halation.h"
#include "tfm_filter_widget.h"
#include "tfm_processing.h"
#include "tfm_halation_gpu.h"

#include <algorithm>
#include <cmath>
#include <QImage>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QPushButton>
#include <QFormLayout>
#include <QGridLayout>
#include <QString>
#include <filter/kis_filter_category_ids.h>
#include <filter/kis_filter_configuration.h>
#include <kis_paint_device.h>
#include <kis_painter.h>
#include <KisGlobalResourcesInterface.h>
#include <KoUpdater.h>
#include <klocalizedstring.h>

namespace {

class HalationWidget final : public TfmFilterWidget
{
public:
    HalationWidget(const QString &id, const QVector<TfmSlider> &sliders, QWidget *parent)
        : TfmFilterWidget(id, sliders, parent, false, {}, {},
                          {{"glow_color", i18n("Glow Color"), QStringLiteral("#ff4a1e")}})
    {
        auto *form = static_cast<QFormLayout *>(layout());
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        struct Look { QString name, color; double threshold, radius, intensity, tint; };
        const auto addLooks = [&](int row, const QString &label, const QVector<Look> &recipes) {
            auto *looks = new QGridLayout;
            for (int i = 0; i < recipes.size(); ++i) {
                const Look look = recipes[i];
                auto *button = new QPushButton(look.name, this);
                button->setAutoDefault(false);
                looks->addWidget(button, i/2, i%2);
                connect(button, &QPushButton::clicked, this, [this, look] {
                    auto c = configuration();
                    c->setProperty("halation_enabled", true);
                    c->setProperty("halation_rgb", true);
                    c->setProperty("glow_mode", "color");
                    c->setProperty("glow_color", look.color);
                    c->setProperty("threshold", look.threshold);
                    c->setProperty("radius", look.radius);
                    c->setProperty("intensity", look.intensity);
                    c->setProperty("tint", look.tint);
                    c->setProperty("blend", 1.);
                    c->setProperty("quality", 48.);
                    setConfiguration(c);
                    emit sigConfigurationItemChanged();
                });
            }
            form->insertRow(row, label, looks);
        };
        addLooks(0, i18n("Film halation"), {
            {i18n("Protected negative"), "#ff642f", .87, 6, .58, .88},
            {i18n("Daylight glint"), "#ff8943", .82, 12, 1.35, .89},
            {i18n("Backlit window"), "#ff8148", .67, 20, 1.05, .78},
            {i18n("Tungsten pinlight"), "#ff401a", .66, 17, 1.95, .98},
            {i18n("Night sign"), "#ff4920", .56, 29, 2.15, .96},
            {i18n("Overexposed headlamp"), "#ff5628", .51, 49, 2.65, .92}
        });
        addLooks(1, i18n("Look"), {
            {i18n("Fine red edge"), "#ff3316", .72, 8, 1.15, .93},
            {i18n("Tungsten amber"), "#ff991f", .58, 21, 1.5, .91},
            {i18n("Rose neon"), "#ff578a", .55, 33, 1.55, .95},
            {i18n("Soft pearl"), "#ffe2bd", .63, 43, 1.25, .48}
        });
        m_enabled = new QCheckBox(i18n("Enable halation"), this);
        m_enabled->setChecked(true);
        form->insertRow(2, m_enabled);
        auto *modes = new QHBoxLayout;
        m_color = new QRadioButton(i18n("Custom color"), this);
        m_mix = new QRadioButton(i18n("Channel mix"), this);
        m_color->setChecked(true);
        modes->addWidget(m_color);
        modes->addWidget(m_mix);
        form->insertRow(3, i18n("Mode"), modes);
        auto *channels = new QHBoxLayout;
        const QStringList labels{i18n("Red"), i18n("Green"), i18n("Blue")};
        for (const auto &label : labels) {
            auto *box = new QCheckBox(label, this);
            box->setChecked(true);
            m_channels.append(box);
            channels->addWidget(box);
            connect(box, &QCheckBox::clicked, this, &KisConfigWidget::sigConfigurationItemChanged);
        }
        form->insertRow(4, i18n("Channels"), channels);
        const auto swatch = form->takeRow(colorButton("glow_color"));
        form->insertRow(5, swatch.labelItem->widget(), swatch.fieldItem->widget());
        delete swatch.labelItem;
        delete swatch.fieldItem;
        const auto changed = [this] { updateControls(); emit sigConfigurationItemChanged(); };
        connect(m_enabled, &QCheckBox::clicked, this, changed);
        connect(m_mix, &QRadioButton::toggled, this, changed);
        updateControls();
    }
    KisPropertiesConfigurationSP configuration() const override
    {
        auto c = TfmFilterWidget::configuration();
        c->setProperty("halation_rgb", m_rgb);
        c->setProperty("halation_enabled", m_enabled->isChecked());
        c->setProperty("glow_mode", m_mix->isChecked() ? "channels" : "color");
        for (int i = 0; i < 3; ++i) c->setProperty(channelKey(i), m_channels[i]->isChecked());
        return c;
    }
    void setConfiguration(const KisPropertiesConfigurationSP c) override
    {
        if (!c) return;
        const QSignalBlocker block(this);
        TfmFilterWidget::setConfiguration(c);
        m_rgb = c->getBool("halation_rgb", false);
        m_enabled->setChecked(c->getBool("halation_enabled",true));
        (c->getString("glow_mode") == "channels" ? m_mix : m_color)->setChecked(true);
        for (int i = 0; i < 3; ++i) m_channels[i]->setChecked(c->getBool(channelKey(i), true));
        updateControls();
    }
private:
    static QString channelKey(int i) { return QStringLiteral("channel_") + QLatin1Char("rgb"[i]); }
    void updateControls()
    {
        const bool on = m_enabled->isChecked(), mix = m_mix->isChecked();
        m_color->setEnabled(on);
        m_mix->setEnabled(on);
        for (auto *box : m_channels) box->setEnabled(on && mix);
        colorButton("glow_color")->setEnabled(on && !mix);
        for (const auto key : {"threshold","radius","intensity","blend","quality"}) setParameterEnabled(key, on);
        setParameterEnabled("tint", on && !mix);
    }
    bool m_rgb = true;
    QCheckBox *m_enabled;
    QRadioButton *m_color, *m_mix;
    QVector<QCheckBox *> m_channels;
};

struct HalationParams {
    double threshold = 0.75;
    double radius = 24.0;
    double intensity = 1.0;
    double tintShift = 1.0;
    double blend = 1.0;
    int samples = 32;
    double colorR = 1.0;
    double colorG = 0.29;
    double colorB = 0.12;
    bool channelR = true;
    bool channelG = true;
    bool channelB = true;
    bool channelMode = false;  // true = R/G/B switches, false = glow colour
};

constexpr double kLumaR = 0.2126, kLumaG = 0.7152, kLumaB = 0.0722;
// Detwiler ratios 9 : 5.5 : 3.5 — red scatters farthest through the film base.
constexpr double kSigmaScaleR = 0.55, kSigmaScaleG = 0.336, kSigmaScaleB = 0.214;

// Colour is stored as "#rrggbb" so it round-trips through KisPropertiesConfiguration.
void parseGlowColor(const QString &text, double *r, double *g, double *b)
{
    *r = 1.0; *g = 0.29; *b = 0.12;
    if (!text.startsWith(QLatin1Char('#')) || text.size() != 7) return;
    bool ok = true;
    const int value = text.midRef(1).toInt(&ok, 16);
    if (!ok) return;
    *r = double((value >> 16) & 0xff) / 255.0;
    *g = double((value >> 8) & 0xff) / 255.0;
    *b = double(value & 0xff) / 255.0;
}

inline QRgb clampedPixel(const QImage &image, int x, int y)
{
    return reinterpret_cast<const QRgb *>(image.constScanLine(std::clamp(y, 0, image.height() - 1)))[std::clamp(x, 0, image.width() - 1)];
}

inline double softEnergy(double luminance, double threshold)
{
    const double soft = 0.06;
    const double lo = threshold - soft;
    const double hi = std::min(1.0, threshold + soft * 0.35);
    double gate = 0.0;
    if (hi > lo) {
        const double t = std::clamp((luminance - lo) / (hi - lo), 0.0, 1.0);
        gate = t * t * (3.0 - 2.0 * t);
    } else if (luminance >= threshold) {
        gate = 1.0;
    }
    return gate * std::max(0.0, luminance - lo);
}

// Film-base halation (not tinted bloom): soft-gated highlights, per-channel
// radii, and additive fill into dark-side headroom. Matches shaders/halation.comp.
struct HalationTap {
    int x, y;
    double weight[3];
};

QVector<HalationTap> halationKernel(const HalationParams &p)
{
    const int samples = std::clamp(p.samples, 8, 64);
    const double scales[] = {kSigmaScaleR, kSigmaScaleG, kSigmaScaleB};
    QVector<HalationTap> taps(samples);
    double sums[3] = {};
    for (int i = 0; i < samples; ++i) {
        const double t = i + 0.5;
        const double distance = std::sqrt(t / samples) * p.radius;
        auto &tap = taps[i];
        tap.x = int(std::cos(t * 2.39996323) * distance);
        tap.y = int(std::sin(t * 2.39996323) * distance);
        for (int c = 0; c < 3; ++c) {
            const double sigma = std::max(1.0, p.radius * scales[c]);
            tap.weight[c] = std::exp(-distance * distance / (2.0 * sigma * sigma));
            sums[c] += tap.weight[c];
        }
    }
    for (auto &tap : taps)
        for (int c = 0; c < 3; ++c) tap.weight[c] /= sums[c];
    return taps;
}

void halationBand(QImage &output, const QImage &source, int y0, int y1,
                  const HalationParams &p, const QVector<HalationTap> &kernel, KoUpdater *updater)
{
    for (int y = y0; y < y1; ++y) {
        if (updater && updater->interrupted()) return;
        QRgb *row = reinterpret_cast<QRgb *>(output.scanLine(y));
        for (int x = 0; x < output.width(); ++x) {
            const QRgb centre = clampedPixel(source, x, y);
            double glowR = 0.0, glowG = 0.0, glowB = 0.0;
            for (const auto &tap : kernel) {
                const QRgb pixel = clampedPixel(source, x + tap.x, y + tap.y);
                const double energy = softEnergy((kLumaR * qRed(pixel) + kLumaG * qGreen(pixel)
                    + kLumaB * qBlue(pixel)) / 255.0, p.threshold);
                glowR += energy * tap.weight[0];
                glowG += energy * tap.weight[1];
                glowB += energy * tap.weight[2];
            }
            const double destLum = std::clamp(
                (kLumaR * qRed(centre) + kLumaG * qGreen(centre) + kLumaB * qBlue(centre)) / 255.0, 0.0, 1.0);
            const double darkBias = 0.4 + 0.6 * std::pow(1.0 - destLum, 0.9);
            glowR *= darkBias * 1.45; glowG *= darkBias * 1.45; glowB *= darkBias * 1.45;
            const double tint = std::clamp(p.tintShift, 0.0, 1.0);
            const double gain = std::clamp(p.intensity, 0.0, 4.0);
            double shapedR, shapedG, shapedB;
            if (p.channelMode) {
                shapedR = glowR * (p.channelR ? 1.0 : 0.0);
                shapedG = glowG * (p.channelG ? 1.0 : 0.0);
                shapedB = glowB * (p.channelB ? 1.0 : 0.0);
            } else {
                shapedR = glowR * (1.0 + (p.colorR - 1.0) * tint);
                shapedG = glowG * (1.0 + (p.colorG - 1.0) * tint);
                shapedB = glowB * (1.0 + (p.colorB - 1.0) * tint);
            }
            shapedR *= gain; shapedG *= gain; shapedB *= gain;
            const double blend = std::clamp(p.blend, 0.0, 1.0);
            auto mixChannel = [&](double base, double light) {
                return std::clamp(base + (255.0 - base) * light * blend, 0.0, 255.0);
            };
            row[x] = qRgba(int(std::lround(mixChannel(qRed(centre), shapedR))),
                           int(std::lround(mixChannel(qGreen(centre), shapedG))),
                           int(std::lround(mixChannel(qBlue(centre), shapedB))),
                           qAlpha(centre));
        }
    }
}

} // namespace

namespace {
tfm::EncodedRgbaImage halationFloat(const tfm::EncodedRgbaImage &source,
                                         const HalationParams &p, KoUpdater *updater)
{
    auto output = source;
    auto *dst = output.pixels.data();
    const auto *src = source.pixels.constData();
    const auto kernel = halationKernel(p);
    const double colours[] = {p.colorR, p.colorG, p.colorB};
    const bool channels[] = {p.channelR, p.channelG, p.channelB};
    tfm::parallelRows(source.height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            if (updater && updater->interrupted()) return;
            for (int x = 0; x < source.width; ++x) {
                double glow[3] = {};
                for (const auto &tap : kernel) {
                    const auto *sample = src + 4 * (std::clamp(y + tap.y, 0, source.height - 1)
                        * source.width + std::clamp(x + tap.x, 0, source.width - 1));
                    const double energy = softEnergy(
                        kLumaR * sample[0] + kLumaG * sample[1] + kLumaB * sample[2], p.threshold);
                    for (int c = 0; c < 3; ++c) glow[c] += energy * tap.weight[c];
                }
                auto *pixel = dst + 4 * (y * source.width + x);
                const double destLum = std::clamp(
                    kLumaR * pixel[0] + kLumaG * pixel[1] + kLumaB * pixel[2], 0.0, 1.0);
                const double darkBias = 0.4 + 0.6 * std::pow(1.0 - destLum, 0.9);
                for (int c = 0; c < 3; ++c) {
                    double light = glow[c] * darkBias * 1.45;
                    const double tint = p.channelMode ? (channels[c] ? 1.0 : 0.0)
                                                      : 1.0 + (colours[c] - 1.0) * p.tintShift;
                    light *= tint * p.intensity;
                    const double headroom = std::max(0.0, 1.0 - std::clamp(double(pixel[c]), 0.0, 1.0));
                    pixel[c] = float(pixel[c] + headroom * light * p.blend);
                }
            }
        }
    });
    return output;
}
}

KisFilterHalation::KisFilterHalation()
    : KisFilter(id(), FiltersCategoryArtisticId, i18n("&Halation..."))
{
    setSupportsAdjustmentLayers(true);
    setColorSpaceIndependence(FULLY_INDEPENDENT);
    // The highlight gather reads a disc far wider than one patch, so Krita's
    // patch threading would clamp every patch to its own neighbourhood.
    setSupportsThreading(false);
}

KisFilterConfigurationSP KisFilterHalation::defaultConfiguration(KisResourcesInterfaceSP r) const
{
    auto c = factoryConfiguration(r);

    c->setProperty("halation_rgb", true);
    tfm::applyBuiltinDefaults(id().id(), c);
    tfm::applyFilterDefaults(id().id(), c);
    return c;
}

KisConfigWidget *KisFilterHalation::createConfigurationWidget(QWidget *p, const KisPaintDeviceSP, bool) const
{
    return new HalationWidget(id().id(), {
        {"threshold", i18n("Threshold"), 0.0, 1.0, 0.75, 0.01, 2},
        {"radius", i18n("Radius"), 1.0, 200.0, 24.0, 1.0, 0},
        {"intensity", i18n("Intensity"), 0.0, 4.0, 1.0, 0.05, 2},
        {"tint", i18n("Tint"), 0.0, 1.0, 1.0, 0.01, 2},
        {"blend", i18n("Blend"), 0.0, 1.0, 1.0, 0.01, 2},
        {"quality", i18n("Quality"), 8.0, 64.0, 32.0, 8.0, 0},
    }, p);
}

QRect KisFilterHalation::neededRect(const QRect &rect, const KisFilterConfigurationSP c, int) const
{
    const int halo = int(std::ceil(std::clamp(c ? c->getDouble("radius", 24.0) : 24.0, 1.0, 200.0)));
    return rect.adjusted(-halo, -halo, halo, halo);
}

QRect KisFilterHalation::changedRect(const QRect &rect, const KisFilterConfigurationSP c, int lod) const
{
    return neededRect(rect, c, lod);
}

void KisFilterHalation::processImpl(KisPaintDeviceSP d, const QRect &r,
                                    const KisFilterConfigurationSP c, KoUpdater *u) const
{
    if (r.isEmpty() || !d || (u && u->interrupted())) return;
    if (c && !c->getBool("halation_enabled", true)) return;
    HalationParams params;
    params.threshold = std::clamp(c ? c->getDouble("threshold", 0.75) : 0.75, 0.0, 1.0);
    params.radius = std::clamp(c ? c->getDouble("radius", 24.0) : 24.0, 1.0, 200.0);
    params.intensity = std::clamp(c ? c->getDouble("intensity", 1.0) : 1.0, 0.0, 4.0);
    params.tintShift = std::clamp(c ? c->getDouble("tint", 1.0) : 1.0, 0.0, 1.0);
    params.blend = std::clamp(c ? c->getDouble("blend", 1.0) : 1.0, 0.0, 1.0);
    params.samples = int(std::clamp(c ? c->getDouble("quality", 32.0) : 32.0, 8.0, 64.0));
    parseGlowColor(c ? c->getString("glow_color", QStringLiteral("#ff4a1e")) : QStringLiteral("#ff4a1e"),
                   &params.colorR, &params.colorG, &params.colorB);
    params.channelR = !c || c->getBool("channel_r", true);
    params.channelG = !c || c->getBool("channel_g", true);
    params.channelB = !c || c->getBool("channel_b", true);
    params.channelMode = c && c->getString("glow_mode", QStringLiteral("color")) == QLatin1String("channels");

    if(params.blend==0.0 || params.intensity==0.0
        || (params.channelMode && !params.channelR && !params.channelG && !params.channelB)) {
        if(u) u->setProgress(100);
        return;
    }

    QRect frame = d->defaultBounds()->bounds();
    if (frame.isEmpty()) frame = d->extent();
    if (frame.isEmpty()) frame = r;
    const QRect outputRect = r.intersected(frame);
    if (outputRect.isEmpty()) return;

    const int halo = int(std::ceil(params.radius));
    const QRect srcRect = outputRect.adjusted(-halo, -halo, halo, halo).intersected(frame);
    // Later regions would otherwise gather the glow an earlier region already
    // wrote back into this device. Read the transaction baseline patch instead.
    KisPaintDeviceSP pristine = new KisPaintDevice(d->colorSpace());
    pristine->prepareClone(d);
    KisPainter::copyAreaOptimizedOldData(srcRect.topLeft(), d, pristine, srcRect);
    if(tfm::requiresFloatProcessing(d)) {
        const auto source=tfm::readEncodedImage(pristine,srcRect);
        if(source.isNull()) return;
        tfm_halation_gpu::Parameters gpu;
        gpu.srcRect = srcRect;
        gpu.outputRect = outputRect;
        gpu.threshold = float(params.threshold);
        gpu.radius = float(params.radius);
        gpu.intensity = float(params.intensity);
        gpu.tintShift = float(params.tintShift);
        gpu.blend = float(params.blend);
        gpu.samples = params.samples;
        gpu.colorR = float(params.colorR);
        gpu.colorG = float(params.colorG);
        gpu.colorB = float(params.colorB);
        gpu.channelR = params.channelR;
        gpu.channelG = params.channelG;
        gpu.channelB = params.channelB;
        gpu.mode = params.channelMode ? 1 : 0;
        tfm::EncodedRgbaImage current;
        QString reason;
        QString device;
        bool usedGpu = false;
        if (tfm::gpuRequested(id().id(), qint64(srcRect.width()) * srcRect.height())) {
            usedGpu = tfm_halation_gpu::renderFloat(source, gpu, current, reason, device,
                                                    [u] { return u && u->interrupted(); });
            if (u && u->interrupted()) return;
            if (!usedGpu) tfm::reportBackend(id().id(), QStringLiteral("cpu"), reason);
        } else {
            tfm::reportBackend(id().id(), QStringLiteral("cpu"), QStringLiteral("CPU selected"));
        }
        if (!usedGpu) current = halationFloat(source, params, u);
        if(u && u->interrupted()) return;
        const auto cropped=current.copy(QRect(outputRect.topLeft()-srcRect.topLeft(),outputRect.size()));
        const bool written=tfm::writeEncodedImage(d,cropped,outputRect);
        tfm::reportBackend(id().id(), usedGpu ? QStringLiteral("gpu") : QStringLiteral("cpu"),
            written ? QString() : QStringLiteral("Float output conversion failed; pixels unchanged"),
            usedGpu ? device : QString());
        if(written && u) u->setProgress(100);
        return;
    }
    const bool legacy = c && !c->getBool("halation_rgb", false);
    const auto source = tfm::readImage(pristine, srcRect, legacy);
    const auto writeOutput = [&](const QImage &image) { tfm::writeImage(d, image, outputRect, legacy); };
    if (source.isNull()) return;

    if (tfm::gpuRequested(id().id(), qint64(srcRect.width()) * srcRect.height())) {
        tfm_halation_gpu::Parameters gpu;
        gpu.srcRect = srcRect;
        gpu.outputRect = outputRect;
        gpu.threshold = float(params.threshold);
        gpu.radius = float(params.radius);
        gpu.intensity = float(params.intensity);
        gpu.tintShift = float(params.tintShift);
        gpu.blend = float(params.blend);
        gpu.samples = params.samples;
        gpu.colorR = float(params.colorR);
        gpu.colorG = float(params.colorG);
        gpu.colorB = float(params.colorB);
        gpu.channelR = params.channelR;
        gpu.channelG = params.channelG;
        gpu.channelB = params.channelB;
        gpu.mode = params.channelMode ? 1 : 0;
        QImage gpuOutput;
        QString reason, device;
        if (tfm_halation_gpu::render(source, gpu, gpuOutput, reason, device, [u] { return u && u->interrupted(); })) {
            if(u && u->interrupted()) return;
            const QImage cropped = gpuOutput.copy(outputRect.x() - srcRect.x(), outputRect.y() - srcRect.y(),
                                                  outputRect.width(), outputRect.height());
            writeOutput(cropped);
            tfm::reportBackend(id().id(), QStringLiteral("gpu"), QString(), device);
            if (u) u->setProgress(100);
            return;
        }
        if(u && u->interrupted()) return;
        tfm::reportBackend(id().id(), QStringLiteral("cpu"), reason);
    } else {
        tfm::reportBackend(id().id(), QStringLiteral("cpu"), QStringLiteral("CPU selected"));
    }

    QImage current(source.size(), QImage::Format_ARGB32);
    const auto kernel = halationKernel(params);
    tfm::parallelRows(current.height(), [&](int y0, int y1) { halationBand(current, source, y0, y1, params, kernel, u); });
    const QImage cropped = current.copy(outputRect.x() - srcRect.x(), outputRect.y() - srcRect.y(),
                                        outputRect.width(), outputRect.height());
    if(u && u->interrupted()) return;
    writeOutput(cropped);
    if (u) u->setProgress(100);
}
