#include "tfm_vibrance.h"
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

using namespace tfm::pointwise;

void applyBand(QImage &image, int y0, int y1, const VibranceParams &p)
{
    for(int y=y0;y<y1;++y) {
        auto *row=reinterpret_cast<QRgb*>(image.scanLine(y));
        for(int x=0;x<image.width();++x) {
            const auto pixel=row[x];
            const auto out=tfm::pointwise::vibrance({qRed(pixel)/255.0,qGreen(pixel)/255.0,qBlue(pixel)/255.0},p,true);
            row[x]=qRgba(int(std::lround(out.r*255.0)),int(std::lround(out.g*255.0)),int(std::lround(out.b*255.0)),qAlpha(pixel));
        }
    }
}

} // namespace

KisFilterVibrance::KisFilterVibrance()
    : KisFilter(id(), FiltersCategoryArtisticId, i18n("&Vibrance..."))
{
    setSupportsAdjustmentLayers(true);
    setColorSpaceIndependence(FULLY_INDEPENDENT);
}

KisFilterConfigurationSP KisFilterVibrance::defaultConfiguration(KisResourcesInterfaceSP r) const
{
    auto c = factoryConfiguration(r);

    tfm::applyBuiltinDefaults(id().id(), c);
    tfm::applyFilterDefaults(id().id(), c);
    return c;
}

KisConfigWidget *KisFilterVibrance::createConfigurationWidget(QWidget *p, const KisPaintDeviceSP, bool) const
{
    return new TfmFilterWidget(id().id(), {
        {"vibrance", i18n("Vibrance"), -100.0, 100.0, 30.0, 1.0, 0},
        {"saturation", i18n("Saturation"), -100.0, 100.0, 0.0, 1.0, 0},
        {"protect_highlights", i18n("Protect Highlights"), 0.0, 1.0, 0.5, 0.01, 2},
        {"blend", i18n("Blend"), 0.0, 1.0, 1.0, 0.01, 2},
    }, p);
}

void KisFilterVibrance::processImpl(KisPaintDeviceSP d, const QRect &r,
                                    const KisFilterConfigurationSP c, KoUpdater *u) const
{
    if (r.isEmpty() || !d || (u && u->interrupted())) return;
    VibranceParams params;
    params.vibrance = std::clamp(c ? c->getDouble("vibrance", 30.0) : 30.0, -100.0, 100.0) / 100.0;
    params.saturation = std::clamp(c ? c->getDouble("saturation", 0.0) : 0.0, -100.0, 100.0) / 100.0;
    params.protect = std::clamp(c ? c->getDouble("protect_highlights", 0.5) : 0.5, 0.0, 1.0);
    params.blend = std::clamp(c ? c->getDouble("blend", 1.0) : 1.0, 0.0, 1.0);

    if (params.blend == 0.0 || (params.vibrance == 0.0 && params.saturation == 0.0)) { if(u) u->setProgress(100); return; }
    if (tfm::requiresFloatProcessing(d)) {
        if (tfm::gpuRequested(id().id(), qint64(r.width()) * r.height())) {
            auto source = tfm::readEncodedImage(d, r);
            if (!source.isNull()) {
                tfm_pointwise_gpu::Parameters gpu;
                gpu.operation = tfm_pointwise_gpu::Operation::Vibrance;
                gpu.outputRect = r;
                gpu.p0 = float(params.vibrance * 100.0);
                gpu.p1 = float(params.saturation * 100.0);
                gpu.p2 = float(params.protect);
                gpu.p3 = float(params.blend);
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
        tfm::transformEncoded(d,r,id().id(),u,[&](float *p,int,int) {
            const auto out=tfm::pointwise::vibrance({p[0],p[1],p[2]},params,false);
            p[0]=float(out.r); p[1]=float(out.g); p[2]=float(out.b);
        });
        return;
    }

    const QImage source = tfm::readImage(d, r, tfm::legacyChannels(c));
    if (source.isNull()) return;
    if (tfm::gpuRequested(id().id(),qint64(r.width())*r.height())) {
        tfm_pointwise_gpu::Parameters gpu;
        gpu.operation = tfm_pointwise_gpu::Operation::Vibrance;
        gpu.outputRect = r;
        gpu.p0 = float(params.vibrance * 100.0);
        gpu.p1 = float(params.saturation * 100.0);
        gpu.p2 = float(params.protect);
        gpu.p3 = float(params.blend);
        QImage output; QString reason, device;
        if (tfm_pointwise_gpu::render(source, gpu, output, reason, device, [u] { return u && u->interrupted(); })) {
            if(u && u->interrupted()) return;
            tfm::writeImage(d, output, r, tfm::legacyChannels(c));
            tfm::reportBackend(id().id(), QStringLiteral("gpu"), QString(), device);
            if (u) u->setProgress(100);
            return;
        }
        if(u && u->interrupted()) return;
        tfm::reportBackend(id().id(), QStringLiteral("cpu"), reason);
    } else {
        tfm::reportBackend(id().id(), QStringLiteral("cpu"), tfm::cpuBackendReason(id().id(),qint64(r.width())*r.height()));
    }

    QImage output = source.copy();
    tfm::parallelRows(output.height(), [&](int y0, int y1) { applyBand(output, y0, y1, params); });
    if(u && u->interrupted()) return;
    tfm::writeImage(d, output, r, tfm::legacyChannels(c));
    if (u) u->setProgress(100);
}
