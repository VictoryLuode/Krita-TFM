#include "tfm_ui_text.h"
#include "tfm_film_grain.h"
#include "tfm_grain_presets.h"
#include "tfm_filter_widget.h"
#include "tfm_processing.h"
#include "tfm_pointwise_gpu.h"
#include "pointwise_math.h"

#include <algorithm>
#include <cmath>
#include <QImage>
#include <filter/kis_filter_category_ids.h>
#include <filter/kis_filter_configuration.h>
#include <kis_paint_device.h>
#include <KisGlobalResourcesInterface.h>
#include <KoUpdater.h>
#include <klocalizedstring.h>

namespace {
struct ToneWeights {
    double shadows, midtones, highlights;
    double at(double luma) const {
        const double x = std::clamp(2. * luma - 1., -1., 1.);
        return midtones + std::abs(x) * ((x < 0. ? shadows : highlights) - midtones);
    }
    void configure(tfm_pointwise_gpu::Parameters &gpu) const {
        gpu.p0 = float(shadows - 1.);
        gpu.p1 = float(midtones - 1.);
        gpu.p2 = float(highlights - 1.);
    }
};

void grainBand(QImage &image, int y0, int y1, double amount, double size, int seed, bool monochrome,
               const QPoint &origin, const ToneWeights &tones)
{
    const int width = image.width();
    const double amplitude = std::clamp(amount, 0.0, 1.0) * 255.0;
    for (int y = y0; y < y1; ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const int gx = origin.x() + x;
            const int gy = origin.y() + y;
            const QRgb p = row[x];
            const double luma = (0.2126 * qRed(p) + 0.7152 * qGreen(p) + 0.0722 * qBlue(p)) / 255.0;
            const double response = tfm::pointwise::grainResponse(luma) * amplitude * tones.at(luma);
            const double nr = tfm::pointwise::filmGrainSample(gx, gy, size, seed, 1, monochrome);
            const double ng = monochrome ? nr : tfm::pointwise::filmGrainSample(gx, gy, size, seed, 2, false);
            const double nb = monochrome ? nr : tfm::pointwise::filmGrainSample(gx, gy, size, seed, 3, false);
            row[x] = qRgba(std::clamp(int(qRed(p) + nr * response), 0, 255),
                           std::clamp(int(qGreen(p) + ng * response), 0, 255),
                           std::clamp(int(qBlue(p) + nb * response), 0, 255), qAlpha(p));
        }
    }
}
}

KisFilterFilmGrain::KisFilterFilmGrain() : KisFilter(id(), FiltersCategoryArtisticId, i18n("&Film Grain...")) { setSupportsAdjustmentLayers(true); setColorSpaceIndependence(FULLY_INDEPENDENT); }
KisFilterConfigurationSP KisFilterFilmGrain::defaultConfiguration(KisResourcesInterfaceSP r) const
{
    auto c = factoryConfiguration(r);      tfm::applyBuiltinDefaults(id().id(), c);
    tfm::applyFilterDefaults(id().id(), c); return c;
}
KisConfigWidget *KisFilterFilmGrain::createConfigurationWidget(QWidget *p, const KisPaintDeviceSP, bool) const
{
    TfmPreset stockMenu{"preset", i18n("Preset"), {}, "super_8"};
    for (const auto &stock : tfm_grain::presets) {
        stockMenu.options.append({QString::fromLatin1(stock.id), i18n(stock.label)});
    }
    stockMenu.options.append({QStringLiteral("custom"), i18n("Custom")});
    return new TfmFilterWidget(id().id(), {
        {"amount", i18n("Amount"), 0, 1, .18, .01, 3},
        {"size", i18n("Size"), .5, 8, 2, .1, 1},
        {"grain_shadows", tfm::uiText(i18n("Shadow grain"), "暗部颗粒"), 0, 2, 1, .05, 2},
        {"grain_midtones", tfm::uiText(i18n("Midtone grain"), "中间调颗粒"), 0, 2, 1, .05, 2},
        {"grain_highlights", tfm::uiText(i18n("Highlight grain"), "高光颗粒"), 0, 2, 1, .05, 2},
        {"seed", i18n("Seed"), 0, 999, 17, 1, 0},
    }, p, true, {stockMenu});
}
void KisFilterFilmGrain::processImpl(KisPaintDeviceSP d, const QRect &r, const KisFilterConfigurationSP c, KoUpdater *u) const
{
    if (r.isEmpty() || !d || (u && u->interrupted())) return;
    const auto preset = tfm_grain::presetFor(c ? c->getString("preset", "custom") : QStringLiteral("super_8"));
    const bool isCustom = QString::fromLatin1(preset.id) == QLatin1String("custom");
    const double amount = isCustom ? (c ? c->getDouble("amount", preset.amount) : preset.amount) : preset.amount;
    const double size = isCustom ? (c ? c->getDouble("size", preset.size) : preset.size) : preset.size;
    const int seed = isCustom ? (c ? c->getInt("seed", preset.seed) : preset.seed) : preset.seed;
    const bool mono = isCustom ? (c ? c->getBool("monochrome", preset.monochrome) : preset.monochrome) : preset.monochrome;
    const auto weight = [&](const char *key) { return std::clamp(c ? c->getDouble(key, 1.) : 1., 0., 2.); };
    const ToneWeights tones{weight("grain_shadows"), weight("grain_midtones"), weight("grain_highlights")};
    if(amount<=0.0) { if(u) u->setProgress(100); return; }
    if(tfm::requiresFloatProcessing(d)) {
        if (tfm::gpuRequested(id().id(), qint64(r.width()) * r.height())) {
            auto source = tfm::readEncodedImage(d, r);
            if (!source.isNull()) {
                tfm_pointwise_gpu::Parameters gpu;
                gpu.operation = tfm_pointwise_gpu::Operation::FilmGrain;
                gpu.outputRect = r;
                gpu.amount = float(amount);
                gpu.size = float(size);
                gpu.seed = float(seed);
                gpu.monochrome = mono ? 1 : 0;
                tones.configure(gpu);
                tfm::EncodedRgbaImage output; QString reason, device;
                if (tfm_pointwise_gpu::renderFloat(source, gpu, output, reason, device,
                        [u] { return u && u->interrupted(); })) {
                    if (u && u->interrupted()) return;
                    if (tfm::writeEncodedImage(d, output, r)) {
                        tfm::reportBackend(id().id(), QStringLiteral("gpu"), QString(), device);
                        if (u) u->setProgress(100);
                        return;
                    }
                    reason = QStringLiteral("Float output conversion failed; pixels unchanged");
                }
                if (u && u->interrupted()) return;
                tfm::reportBackend(id().id(), QStringLiteral("cpu"), reason);
            }
        } else {
            tfm::reportBackend(id().id(), QStringLiteral("cpu"),
                               tfm::cpuBackendReason(id().id(), qint64(r.width()) * r.height()));
        }
        tfm::transformEncoded(d,r,id().id(),u,[&](float *p,int gx,int gy) {
            const double luma=0.2126*p[0]+0.7152*p[1]+0.0722*p[2];
            const double response=tfm::pointwise::grainResponse(luma)*std::clamp(amount,0.0,1.0)*tones.at(luma);
            for(int channel=0;channel<3;++channel) {
                const double noise=tfm::pointwise::filmGrainSample(gx,gy,size,seed,channel+1,mono);
                p[channel]+=float(noise*response);
            }
        });
        return;
    }
    QImage image = tfm::readImage(d, r, tfm::legacyChannels(c)); if (image.isNull()) return;
    const QPoint frameOffset = r.topLeft();
    if (tfm::gpuRequested(id().id(),qint64(r.width())*r.height(), true)) {
        tfm_pointwise_gpu::Parameters gpu;
        gpu.operation = tfm_pointwise_gpu::Operation::FilmGrain;
        gpu.outputRect = r;
        gpu.amount = float(amount);
        gpu.size = float(size);
        gpu.seed = float(seed);
        gpu.monochrome = mono ? 1 : 0;
        tones.configure(gpu);
        QImage output;
        QString reason, device;
        if (tfm_pointwise_gpu::render(image, gpu, output, reason, device, [u] { return u && u->interrupted(); })) {
            if(u && u->interrupted()) return;
            tfm::writeImage(d, output, r, tfm::legacyChannels(c));
            tfm::reportBackend(id().id(), QStringLiteral("gpu"), QString(), device);
            if (u) u->setProgress(100);
            return;
        }
        if(u && u->interrupted()) return;
        tfm::reportBackend(id().id(), QStringLiteral("cpu"), reason);
    } else {
        tfm::reportBackend(id().id(), QStringLiteral("cpu"), tfm::cpuBackendReason(id().id(),qint64(r.width())*r.height(), true));
    }
    tfm::parallelRows(image.height(), [&](int y0, int y1) { grainBand(image, y0, y1, amount, size, seed, mono, frameOffset, tones); });
    if(u && u->interrupted()) return;
    tfm::writeImage(d, image, r, tfm::legacyChannels(c)); if (u) u->setProgress(100);
}
