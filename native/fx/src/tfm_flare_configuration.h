#pragma once

#include <filter/kis_filter_configuration.h>
#include <QMutex>
#include <QRect>
#include <QImage>
#include "tfm_flare_gpu.h"

// The scheduler queries the configuration before it provides a paint device.
// Keep the owning canvas size with the configuration, including legacy XML
// that never stored frame dimensions. Do not serialize document references.
class TfmFlareConfiguration final : public KisFilterConfiguration
{
public:
    explicit TfmFlareConfiguration(KisResourcesInterfaceSP resources)
        : KisFilterConfiguration(QStringLiteral("tfm_lens_flare"), 1, resources) {}

    TfmFlareConfiguration(const KisFilterConfiguration &base, QRect frame)
        : KisFilterConfiguration(base), m_canvas(frame) {}

    KisFilterConfigurationSP clone() const override
    {
        return new TfmFlareConfiguration(*this, canvas());
    }

    QRect canvas() const
    {
        QMutexLocker lock(&m_mutex);
        return m_canvas;
    }

    bool bindCanvas(QRect frame)
    {
        QMutexLocker lock(&m_mutex);
        if (m_canvas == frame) return false;
        m_canvas = frame;
        return true;
    }

    // Share the optical map only across tiles of this configuration. Compare
    // pixels as well as parameters so same-size edits cannot reuse stale light.
    struct Prepared {
        QString settings;
        QSize size;
        QImage bytes;
        QVector<float> floats;
        QVector<tfm_flare_gpu::FlareSource> lights;
        tfm_flare_gpu::HaloMap halo;
    };
    Prepared prepared() const { QMutexLocker lock(&m_mutex); return m_prepared; }
    void remember(Prepared result) const { QMutexLocker lock(&m_mutex); m_prepared = std::move(result); }

    static QRect storedCanvas(const KisPropertiesConfiguration &config)
    {
        return {config.getInt("frame_x"), config.getInt("frame_y"),
                config.getInt("frame_width"), config.getInt("frame_height")};
    }

private:
    mutable QMutex m_mutex;
    QRect m_canvas;
    mutable Prepared m_prepared;
};
