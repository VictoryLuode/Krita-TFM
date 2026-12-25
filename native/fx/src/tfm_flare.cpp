#include "tfm_ui_text.h"
#include "tfm_flare.h"
#include "tfm_flare_configuration.h"
#include "tfm_flare_source_picker.h"
#include "tfm_flare_halo.h"
#include <QComboBox>
#include <QDoubleSpinBox>
#include "tfm_center_pad.h"
#include <QGroupBox>
#include <QLabel>
#include <QGridLayout>
#include <QFormLayout>
#include <QPushButton>
#include "tfm_filter_widget.h"
#include "tfm_processing.h"
#include "tfm_flare_gpu.h"

#include <algorithm>
#include <cmath>
#include <QImage>
#include <QVector>
#include <filter/kis_filter_category_ids.h>
#include <filter/kis_filter_configuration.h>
#include <kis_paint_device.h>
#include <kis_painter.h>
#include <kis_lod_transform.h>
#include <kis_default_bounds.h>
#include <KisGlobalResourcesInterface.h>
#include <KoUpdater.h>
#include <klocalizedstring.h>

namespace {

QVector<QPointF> manualLights(const KisPropertiesConfigurationSP &config)
{
    QVector<QPointF> points;
    if (!config) return points;
    const int count = std::clamp(config->getInt("manual_count", 0), 0, TfmFlareSourcePicker::maxLights);
    for (int i = 0; i < count; ++i) {
        const double x = config->getDouble(QStringLiteral("light_x_%1").arg(i), -1);
        const double y = config->getDouble(QStringLiteral("light_y_%1").arg(i), -1);
        if (x >= 0 && x <= 1 && y >= 0 && y <= 1) points.append({x, y});
    }
    return points;
}

// The scheduler asks for input before processImpl receives a paint device.
class LensFlareWidget final : public TfmFilterWidget
{
public:
    LensFlareWidget(const QString &id, const QVector<TfmSlider> &sliders,
                    QWidget *parent, KisPaintDeviceSP device)
        : TfmFilterWidget(id, sliders, parent, false, {{"lens_model", i18n("Lens Style"),
            {{"modern", i18n("Modern spherical")}, {"vintage", i18n("Vintage spherical")},
             {"anamorphic", i18n("Anamorphic cinema")}, {"classic", i18n("Classic (previous version)")},
             {"clean_prime", i18n("Clean low-flare prime")},
             {"blue_prime", i18n("Blue-coated prime")},
             {"amber_scope", i18n("Amber anamorphic")},
             {"silver_scope", i18n("Silver anamorphic")}}, "modern"}})
    {
        auto *form = static_cast<QFormLayout *>(layout());
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        auto *effects = new QGridLayout;
        const QVector<QPair<QString,QString>> switches = {
            {"glow_enabled", i18n("Glow")}, {"rings_enabled", i18n("Rings")},
            {"ghosts_enabled", i18n("Ghosts")}, {"star_enabled", i18n("Starburst")},
            {"streak_enabled", i18n("Lens streak")}
        };
        for (int i = 0; i < switches.size(); ++i) {
            const auto key = switches[i].first;
            auto *box = new QCheckBox(switches[i].second, this);
            box->setObjectName(key);
            box->setChecked(key != "rings_enabled" && key != "star_enabled");
            m_effects.insert(key, box);
            effects->addWidget(box, i / 3, i % 3);
            connect(box, &QCheckBox::clicked, this, [this, key](bool enabled) {
                if (enabled && key == "rings_enabled" && selectedRings() == 0)
                    m_rainbow->setChecked(true);
                if (enabled && key == "star_enabled") {
                    auto config = configuration();
                    if (config->getDouble("star_strength") == 0.) {
                        config->setProperty("star_strength", 1.);
                        setConfiguration(config);
                    }
                }
                updateEffects();
                emit sigConfigurationItemChanged();
            });
        }
        auto *groups = new QHBoxLayout;
        auto addRingGroup = [&](const QString &title, const QVector<QPair<QString,QString>> &shapes) {
            auto *group = new QGroupBox(title, this);
            auto *column = new QVBoxLayout(group);
            column->setSpacing(2);
            for (const auto &shape : shapes) {
                auto *box = new QCheckBox(shape.second, group);
                box->setObjectName(shape.first);
                column->addWidget(box);
                m_rings.append(box);
                if (shape.first == "vintage_rainbow") m_rainbow = box;
                connect(box, &QCheckBox::clicked, this, [this] {
                    m_effects["rings_enabled"]->setChecked(selectedRings() != 0);
                    updateEffects();
                    emit sigConfigurationItemChanged();
                });
            }
            column->addStretch();
            groups->addWidget(group, 1);
        };
        addRingGroup(i18n("Ring shapes"), {
            {"single", i18n("Single ring")}, {"double", i18n("Double ring")},
            {"prism", i18n("Prismatic ring")}, {"hex", i18n("Hexagonal aperture")},
            {"arc", i18n("Crescent arc")}
        });
        addRingGroup(i18n("Vintage rings"), {
            {"vintage_rainbow", i18n("Rainbow ring")}, {"vintage_sweep", i18n("Sweeping arc")},
            {"vintage_twin", i18n("Double rainbow")}, {"vintage_crescent", i18n("Rose crescent")}
        });
        m_lens = qobject_cast<QComboBox *>(form->itemAt(0, QFormLayout::FieldRole)->widget());
        connect(m_lens, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateEffects(); });
        form->insertRow(1, i18n("Effects"), effects);
        m_ringOptions = new QWidget(this);
        groups->setContentsMargins(0,0,0,0);
        m_ringOptions->setLayout(groups);
        form->insertRow(2, m_ringOptions);
        m_details = new QCheckBox(i18n("Fine adjustments"), this);
        connect(m_details, &QCheckBox::clicked, this, [this]{ updateEffects(); });
        updateEffects();
        m_picker = new TfmFlareSourcePicker(this);
        form->insertRow(3, m_picker);
        m_auto = new QPushButton(i18n("Use automatic lights"), this);
        m_auto->setAutoDefault(false);
        auto *sourceTools = new QHBoxLayout;
        sourceTools->addWidget(new QLabel(i18n("Click lights in preview"), this));
        sourceTools->addStretch();
        sourceTools->addWidget(m_auto);
        form->insertRow(4, sourceTools);
        auto *looks = new QComboBox(this);
        looks->addItems({i18n("Apply a look?"), i18n("Classic lens"), i18n("Soft streetlamp"), i18n("Ghost reflections"), i18n("Night street starburst")});
        looks->addItem(i18n("Rainy street lamp"), QVariantMap{
            {"lens_model","clean_prime"}, {"f_stop",3.2}, {"halo_strength",1.35}, {"halo_size",1.25},
            {"core_glow",1.05}, {"outer_glow",1.6}, {"ghosts_enabled",false}});
        looks->addItem(i18n("Faded rainbow backlight"), QVariantMap{
            {"lens_model","vintage"}, {"halo_style","vintage_rainbow"}, {"f_stop",2.2},
            {"halo_strength",.60}, {"halo_size",1.18}, {"outer_glow",.75}, {"tint",.43},
            {"ghost_strength",.16}, {"ghost_size",1.15}});
        looks->addItem(i18n("Rose edge light"), QVariantMap{
            {"lens_model","vintage"}, {"halo_style","vintage_crescent"}, {"f_stop",1.8},
            {"halo_strength",.82}, {"halo_size",1.32}, {"core_glow",.72}, {"outer_glow",.68},
            {"tint",.78}, {"ghosts_enabled",false}});
        looks->addItem(i18n("Amber cinema streak"), QVariantMap{
            {"lens_model","amber_scope"}, {"f_stop",2.8}, {"halo_strength",1.18},
            {"halo_size",1.15}, {"outer_glow",1.55}, {"core_glow",.64}, {"ghost_strength",.30},
            {"length",.42}, {"decay",2.}});
        looks->addItem(i18n("Blue glass reflections"), QVariantMap{
            {"lens_model","blue_prime"}, {"f_stop",2.}, {"halo_strength",.45}, {"outer_glow",.56},
            {"ghost_strength",1.35}, {"ghost_size",1.10}, {"length",.43}, {"decay",4.}});
        looks->addItem(i18n("Eight-point city lights"), QVariantMap{
            {"lens_model","modern"}, {"f_stop",13.}, {"halo_strength",.64}, {"halo_size",.75},
            {"star_strength",1.55}, {"aperture_blades",8}, {"blade_rotation",18.},
            {"ghost_strength",.12}, {"decay",2.}});
        form->insertRow(1, i18n("Look"), looks);
        form->insertRow(6, m_details);
        connect(looks, QOverload<int>::of(&QComboBox::activated), this, [this, looks](int index) {
            if (index < 1) return;
            const auto settings = looks->itemData(index).toMap();
            if (!settings.isEmpty()) {
                auto config = configuration();
                auto *filter = static_cast<KisFilterConfiguration *>(config.data());
                // Start each complete look from the same optical settings. Source
                // detection and manual picks belong to the shot.
                const auto threshold = config->getDouble("threshold", .85);
                const auto sources = config->getInt("sources", 1);
                tfm::applyBuiltinDefaults(filter->name(), filter);
                config->setProperty("threshold", threshold);
                config->setProperty("sources", sources);
                config->setProperty("extra_ring_mask", 0);
                for (auto it = settings.cbegin(); it != settings.cend(); ++it)
                    config->setProperty(it.key(), it.value());
                setConfiguration(config);
                looks->setCurrentIndex(0);
                emit sigConfigurationItemChanged();
                return;
            }
            struct Look { double halo, radius, ghosts, size, spread; int count; };
            static constexpr Look styles[] = {{1,1,1,1,.35,3}, {.75,.55,.15,.8,.26,2}, {.3,.7,1.3,1.8,.32,5}, {.48,.75,.18,.85,.3,2}};
            const auto &style = styles[index-1];
            auto config = configuration();
            config->setProperty("halo_strength", style.halo);
            config->setProperty("halo_size", style.radius);
            config->setProperty("ghost_strength", style.ghosts);
            config->setProperty("ghost_size", style.size);
            config->setProperty("length", style.spread);
            config->setProperty("decay", style.count);
            config->setProperty("star_strength", index == 4 ? 1.8 : 0.);
            config->setProperty("star_enabled", index == 4);
            if (index == 4) {
                config->setProperty("f_stop", 11.);
                config->setProperty("aperture_blades", 6);
                config->setProperty("blade_rotation", 12.);
            }
            setConfiguration(config);
            looks->setCurrentIndex(0);
            emit sigConfigurationItemChanged();
        });
        m_picker->edited = [this] { updateSourceMode(); emit sigConfigurationItemChanged(); };
        connect(m_auto, &QPushButton::clicked, this, [this] {
            m_picker->setPoints({});
            m_picker->edited();
        });
        updateSourceMode();
        if (device) {
            const auto bounds = device->defaultBounds();
            QRect frame = bounds->bounds();
            if (frame.isEmpty() || frame == KisDefaultBounds().bounds()) frame = device->exactBounds();
            m_picker->setSource(device, frame);
            if (!frame.isEmpty()) m_frame = KisLodTransform(bounds->currentLevelOfDetail()).mapInverted(frame);
        }
    }

    KisPropertiesConfigurationSP configuration() const override
    {
        auto config = TfmFilterWidget::configuration();
        for (auto it = m_effects.cbegin(); it != m_effects.cend(); ++it)
            config->setProperty(it.key(), it.value()->isChecked());
        QString primary = QStringLiteral("soft");
        int extra = selectedRings();
        for (auto *box : m_rings) {
            if (!box->isChecked()) continue;
            primary = box->objectName();
            extra &= ~tfm_flare::ringBit(tfm_flare::haloStyle(primary));
            break;
        }
        config->setProperty("halo_style", primary);
        config->setProperty("extra_ring_mask", extra);
        const auto &points = m_picker->points();
        config->setProperty("manual_count", points.size());
        for (int i = 0; i < points.size(); ++i) {
            config->setProperty(QStringLiteral("light_x_%1").arg(i), points[i].x());
            config->setProperty(QStringLiteral("light_y_%1").arg(i), points[i].y());
        }
        if (!m_frame.isEmpty()) {
            config->setProperty("frame_x", m_frame.x());
            config->setProperty("frame_y", m_frame.y());
            config->setProperty("frame_width", m_frame.width());
            config->setProperty("frame_height", m_frame.height());
        }
        auto *base = static_cast<KisFilterConfiguration *>(config.data());
        return new TfmFlareConfiguration(*base, m_frame);
    }
    void setConfiguration(const KisPropertiesConfigurationSP config) override
    {
        if (!config) return;
        TfmFilterWidget::setConfiguration(config);
        const int mask = tfm_flare::ringBit(tfm_flare::haloStyle(config->getString("halo_style"))) |
                         config->getInt("extra_ring_mask", 0);
        for (auto *box : m_rings)
            box->setChecked(mask & tfm_flare::ringBit(tfm_flare::haloStyle(box->objectName())));
        for (auto it = m_effects.cbegin(); it != m_effects.cend(); ++it)
            it.value()->setChecked(config->getBool(it.key(), true));
        if (!mask) m_effects["rings_enabled"]->setChecked(false);
        if (config->getDouble("star_strength",0.) <= 0.) m_effects["star_enabled"]->setChecked(false);
        updateEffects();
        m_picker->setPoints(manualLights(config));
        updateSourceMode();
    }
private:
    int selectedRings() const
    {
        int mask = 0;
        for (auto *box : m_rings)
            if (box->isChecked()) mask |= tfm_flare::ringBit(tfm_flare::haloStyle(box->objectName()));
        return mask;
    }
    void updateEffects()
    {
        const bool star = m_effects["star_enabled"]->isChecked();
        const bool detail = m_details->isChecked();
        const bool rings = m_effects["rings_enabled"]->isChecked();
        m_ringOptions->setVisible(rings);
        for (const auto key : {"star_strength", "blade_rotation", "aperture_blades"})
            setParameterVisible(key, star && (detail || QString::fromLatin1(key)=="star_strength"));
        const bool ghosts = m_effects["ghosts_enabled"]->isChecked();
        setParameterVisible("edge_falloff", detail);
        setParameterVisible("ghost_strength", ghosts);
        for (const auto key : {"ghost_size", "decay", "length"}) setParameterVisible(key, detail && ghosts);
        setParameterVisible("core_glow", detail && m_effects["glow_enabled"]->isChecked());
        setParameterVisible("f_stop", detail || star);
        setParameterVisible("tint", detail);
        for (const auto key : {"star_strength", "blade_rotation", "aperture_blades"}) setParameterEnabled(key, star);
        for (const auto key : {"ghost_strength","ghost_size","decay","length"})
            setParameterEnabled(key, m_effects["ghosts_enabled"]->isChecked());
        setParameterEnabled("core_glow", m_effects["glow_enabled"]->isChecked());
        const bool hasStreak = tfm_flare::lensResponse(tfm_flare::lensModel(m_lens->currentData().toString())).streakGain > 0;
        m_effects["streak_enabled"]->setVisible(hasStreak);
        setParameterVisible("outer_glow", detail && (m_effects["glow_enabled"]->isChecked() ||
                            (hasStreak && m_effects["streak_enabled"]->isChecked())));
        setParameterEnabled("outer_glow", m_effects["glow_enabled"]->isChecked() ||
                            (hasStreak && m_effects["streak_enabled"]->isChecked()));
    }
    QHash<QString,QCheckBox*> m_effects;
    QWidget *m_ringOptions;
    QCheckBox *m_details;
    QComboBox *m_lens;
    QVector<QCheckBox *> m_rings;
    QCheckBox *m_rainbow = nullptr;
    void updateSourceMode()
    {
        const bool automatic = m_picker->points().isEmpty();
        m_auto->setEnabled(!automatic);
        setParameterVisible("sources", automatic);
        setParameterVisible("threshold", automatic);
    }
    TfmFlareSourcePicker *m_picker;
    QPushButton *m_auto;
    QRect m_frame;
};

QRect flareFrame(const KisFilterConfigurationSP &config, int lod)
{
    if (!config) return {};
    const auto *flare = dynamic_cast<const TfmFlareConfiguration *>(config.data());
    QRect frame = flare ? flare->canvas() : QRect();
    if (frame.isEmpty()) frame = TfmFlareConfiguration::storedCanvas(*config);
    if (frame.isEmpty() || !lod) return frame;
    return KisLodTransform::scaledRect(KisLodTransform::alignedRect(frame, lod), lod);
}

// Every helper below mirrors the matching function in shaders/flare.comp so the
// CPU fallback and the Vulkan path produce the same image.

double ramp(double lowEdge, double highEdge, double x)
{
    const double t = std::clamp((x - lowEdge) / std::max(highEdge - lowEdge, 1e-6), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

struct Rgb { double r, g, b; };

Rgb dispersion(double t, double tintShift)
{
    t = std::clamp(t, 0.0, 1.0);
    const Rgb warm{1.0, 0.55, 0.25};
    const Rgb cool{0.25, 0.45, 1.0};
    const Rgb tinted{warm.r + (cool.r - warm.r) * t,
                     warm.g + (cool.g - warm.g) * t,
                     warm.b + (cool.b - warm.b) * t};
    const double k = std::clamp(tintShift, 0.0, 1.0);
    // tintShift 0 keeps the glow neutral, 1 applies full dispersion colour.
    return Rgb{1.0 + (tinted.r - 1.0) * k, 1.0 + (tinted.g - 1.0) * k, 1.0 + (tinted.b - 1.0) * k};
}

double luminanceAt(const QImage &image, int x, int y)
{
    const QRgb p = reinterpret_cast<const QRgb *>(image.constScanLine(std::clamp(y, 0, image.height() - 1)))[std::clamp(x, 0, image.width() - 1)];
    return (0.2126 * qRed(p) + 0.7152 * qGreen(p) + 0.0722 * qBlue(p)) / 255.0;
}

struct FlareParams {
    tfm_flare_gpu::Mode mode = tfm_flare_gpu::Mode::GhostFlare;
    double threshold = 0.85;
    double length = 0.35;
    double intensity = 1.0;
    double tintShift = 1.0;
    double decay = 3.0;
    double aspect = 0.02;
    double blend = 1.0;
    tfm_flare::Optics optics;
    tfm_flare::HaloStyle haloStyle = tfm_flare::HaloStyle::Soft;
    double coreStrength = 1, veilStrength = 1;
    double haloStrength = 1, haloSize = 1, ghostStrength = 1, ghostSize = 1;
    QVector<tfm_flare_gpu::FlareSource> lights;
    tfm_flare_gpu::HaloMap halo;
    int maxSources = 1;
};

Rgb ghostFlare(double u, double v, const QVector<tfm_flare_gpu::FlareSource> &sources, const FlareParams &p)
{
    Rgb acc{0.0, 0.0, 0.0};
    const int count = p.ghostStrength > 0 ? std::min(int(sources.size()), 8) : 0;
    const int ghosts = std::clamp(int(p.decay), 1, 6);
    for (int s = 0; s < count; ++s) {
        const tfm_flare_gpu::FlareSource &source = sources[s];
        const double axisX = 0.5 - source.x;
        const double axisY = 0.5 - source.y;
        // Ghosts march along the source->centre axis and out the far side,
        // which is how a real lens reflects a bright point.
        for (int g = 1; g <= ghosts; ++g) {
            const double t = double(g) / double(ghosts);
            const double ghostX = source.x + axisX * (1.0 + t) * (2.0 * p.length / 0.35);
            const double ghostY = source.y + axisY * (1.0 + t) * (2.0 * p.length / 0.35);
            const double radius = std::max(0.004, double(source.radius) * (0.10 + 0.18 * t)) * p.ghostSize;
            const double dx = u - ghostX, dy = v - ghostY;
            const double d = std::sqrt(dx * dx + dy * dy) / radius;
            const double disc = (1.0 - ramp(0.35, 1.0, d)) * (1.0 - t * 0.55) * p.ghostStrength;
            const Rgb tint = dispersion(t, p.tintShift);
            acc.r += tint.r * disc * source.strength;
            acc.g += tint.g * disc * source.strength;
            acc.b += tint.b * disc * source.strength;
        }
    }
    if (p.halo.width) {
        const auto &map = p.halo;
        const double x = std::clamp(u * map.width - .5, 0., double(map.width - 1));
        const double y = std::clamp(v * map.height - .5, 0., double(map.height - 1));
        const int x0 = int(x), y0 = int(y);
        const int x1 = std::min(x0 + 1, map.width-1), y1 = std::min(y0 + 1, map.height-1);
        const auto sample = [&](int c) {
            const float *rgb = map.rgb.constData() + c;
            const double top = rgb[3*(y0*map.width+x0)] * (1-(x-x0)) + rgb[3*(y0*map.width+x1)] * (x-x0);
            const double bottom = rgb[3*(y1*map.width+x0)] * (1-(x-x0)) + rgb[3*(y1*map.width+x1)] * (x-x0);
            return top * (1-(y-y0)) + bottom * (y-y0);
        };
        acc.r += sample(0);
        acc.g += sample(1);
        acc.b += sample(2);
    }
    const double k = std::clamp(p.intensity, 0.0, 4.0);
    return Rgb{acc.r * k, acc.g * k, acc.b * k};
}

Rgb anamorphicStreak(double u, double v, const QVector<tfm_flare_gpu::FlareSource> &sources, const FlareParams &p)
{
    Rgb acc{0.0, 0.0, 0.0};
    const int count = std::clamp(int(sources.size()), 1, 8);
    const double aspect = std::max(0.002, p.aspect);
    const double falloff = std::max(0.05, p.decay);
    const double span = std::max(0.001, p.length);
    for (int s = 0; s < count; ++s) {
        const tfm_flare_gpu::FlareSource &source = sources[s];
        const double dx = u - source.x;
        const double dy = v - source.y;
        // Horizontal bar: exponential falloff along x, tight Gaussian along y.
        const double along = std::abs(dx) / span;
        const double across = dy / aspect;
        const double bar = std::exp(-along / falloff) * std::exp(-across * across);
        const Rgb tint = dispersion(std::clamp(along, 0.0, 1.0), p.tintShift);
        acc.r += tint.r * bar * source.strength;
        acc.g += tint.g * bar * source.strength;
        acc.b += tint.b * bar * source.strength;
    }
    const double k = std::clamp(p.intensity, 0.0, 4.0);
    return Rgb{acc.r * k, acc.g * k, acc.b * k};
}

template <typename Sample>
Rgb lightRays(double u, double v, int width,int height,Sample sample, const QVector<tfm_flare_gpu::FlareSource> &sources, const FlareParams &p)
{
    const tfm_flare_gpu::FlareSource &primary = sources[0];
    const double toX = primary.x - u;
    const double toY = primary.y - v;
    const double distance = std::sqrt(toX * toX + toY * toY);
    if (distance <= 0.0001) return Rgb{0.0, 0.0, 0.0};
    const double dirX = toX / distance, dirY = toY / distance;
    const int taps = 32;
    const double span = std::clamp(p.length, 0.01, 1.0);
    const double falloff = std::max(0.1, p.decay);
    double sum = 0.0;
    for (int i = 0; i < taps; ++i) {
        const double t = double(i) / double(taps);
        const double px = u + dirX * (t * span * distance);
        const double py = v + dirY * (t * span * distance);
        const double luminance = sample(int(px*width),int(py*height));
        sum += std::max(0.0, luminance - p.threshold) * std::exp(-t * falloff);
    }
    sum /= double(taps);
    const double k = std::clamp(p.intensity, 0.0, 4.0) * primary.strength;
    return Rgb{1.0 * sum * k, 0.92 * sum * k, 0.78 * sum * k};
}

void flareBand(QImage &output, const QImage &source, const QRect &frame, const QRect &tile, int y0, int y1,
               const QVector<tfm_flare_gpu::FlareSource> &sources, const FlareParams &p)
{
    const int width = output.width();
    for (int y = y0; y < y1; ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(output.scanLine(y));
        const double v = (tile.y()-frame.y()+y+.5)/frame.height();
        for (int x = 0; x < width; ++x) {
            const QRgb base = reinterpret_cast<const QRgb *>(source.constScanLine(y))[x];
            const double u = (tile.x()-frame.x()+x+.5)/frame.width();
            Rgb glow;
            if (p.mode == tfm_flare_gpu::Mode::GhostFlare) glow = ghostFlare(u, v, sources, p);
            else if (p.mode == tfm_flare_gpu::Mode::Anamorphic) glow = anamorphicStreak(u, v, sources, p);
            else glow = lightRays(u,v,source.width(),source.height(),[&](int x,int y) { return luminanceAt(source,x,y); },sources,p);
            auto channel = [&](double baseValue, double glowValue) {
                const double capped = std::clamp(glowValue * 255.0, 0.0, 255.0);
                const double combined = 255.0 - (255.0 - baseValue) * (255.0 - capped) / 255.0;
                return std::clamp(baseValue + (combined - baseValue) * std::clamp(p.blend, 0.0, 1.0), 0.0, 255.0);
            };
            row[x] = qRgba(int(std::lround(channel(qRed(base), glow.r))),
                           int(std::lround(channel(qGreen(base), glow.g))),
                           int(std::lround(channel(qBlue(base), glow.b))),
                           qAlpha(base));
        }
    }
}

// Shared driver: both the CPU and GPU paths need the same detected sources and
// the same whole-frame source region, so they cannot drift apart.
void runFlare(KisPaintDeviceSP d, const QRect &r,
              const KisFilterConfigurationSP c, KoUpdater *u,
              const FlareParams &requested, const QString &id)
{
    if (r.isEmpty() || !d || (u && u->interrupted())) return;
    if(requested.blend<=0.0 || requested.intensity<=0.0) { if(u) u->setProgress(100); return; }
    if (requested.mode == tfm_flare_gpu::Mode::GhostFlare && requested.ghostStrength == 0 &&
        requested.optics.starStrength == 0 && !requested.optics.glowEnabled && !requested.optics.ringsEnabled &&
        !(requested.optics.streakEnabled && tfm_flare::lensResponse(requested.optics.model).streakGain > 0)) return;
    QRect frame = d->defaultBounds()->bounds();
    if (frame.isEmpty() || frame == KisDefaultBounds().bounds()) {
        frame = flareFrame(c, d->defaultBounds()->currentLevelOfDetail());
        if (frame.isEmpty()) frame = d->extent();
    }
    if (frame.isEmpty()) frame = r;
    const QRect outputRect = r.intersected(frame);
    if (outputRect.isEmpty()) return;
    const bool streak = requested.mode == tfm_flare_gpu::Mode::Anamorphic;
    const QRect srcRect = streak ? outputRect : frame;
    // Filter layers call processImpl once per region and write each result back
    // into d, so later regions would otherwise detect the flare already drawn by
    // earlier ones and grow extra streaks. Read the transaction baseline instead.
    KisPaintDeviceSP pristine = new KisPaintDevice(d->colorSpace());
    pristine->prepareClone(d);
    KisPainter::copyAreaOptimizedOldData(srcRect.topLeft(), d, pristine, srcRect);
    FlareParams params = requested;
    params.optics.legacyChannels = tfm::legacyChannels(c) && !tfm_flare::usesCalibratedRgb(params.optics.model);
    const auto cancelled = [u] { return u && u->interrupted(); };
    const auto prepareSources = [&](const auto &source) {
        auto lights = params.lights;
        if (params.mode == tfm_flare_gpu::Mode::GhostFlare) {
            const auto *cache = dynamic_cast<const TfmFlareConfiguration *>(c.data());
            const bool tiled = cache && frame != outputRect;
            TfmFlareConfiguration::Prepared input;
            if (tiled) {
                input.settings = c->toXML();
                input.size = frame.size();
                if constexpr (std::is_same_v<std::decay_t<decltype(source)>, QImage>) input.bytes = source;
                else input.floats = source.pixels;
            }
            const auto cached = tiled ? cache->prepared() : TfmFlareConfiguration::Prepared{};
            if (tiled && cached.size == input.size && cached.settings == input.settings &&
                cached.bytes == input.bytes && cached.floats == input.floats) {
                lights = cached.lights;
                params.halo = cached.halo;
            } else {
                tfm_flare::prepareLights(source, srcRect.size(), params.threshold, params.haloSize, params.haloStyle,
                    params.haloStrength, params.coreStrength, params.veilStrength, params.optics, params.maxSources, lights, params.halo, cancelled);
                const qint64 bytes = input.bytes.sizeInBytes() + 4LL*(input.floats.size()+qint64(params.halo.rgb.size()));
                if (tiled && !cancelled() && bytes <= 160LL*1024*1024) {
                    input.lights = lights;
                    input.halo = params.halo;
                    cache->remember(std::move(input));
                }
            }
            // The photographic profiles include their reflections in the shared map.
            if (params.optics.model != tfm_flare::LensModel::Classic) params.ghostStrength = 0;
        } else if (params.mode == tfm_flare_gpu::Mode::Anamorphic) {
            const auto center = [&](const char *axis) { return float(std::clamp(c ? c->getDouble(axis,.5) : .5, 0., 1.)); };
            lights = {tfm_flare_gpu::FlareSource{center("center_x"), center("center_y"), 1.f, 0.06f}};
        } else {
            lights = tfm_flare_gpu::detectSources(source, params.threshold, params.maxSources);
        }
        return lights;
    };
    if(tfm::requiresFloatProcessing(d)) {
        const auto source=tfm::readEncodedImage(pristine,srcRect);
        if(source.isNull()) return;
        const auto sources = prepareSources(source);
        if (sources.isEmpty() || cancelled()) return;
        const bool wantGpu = tfm::gpuRequested(id, qint64(srcRect.width()) * srcRect.height());
        if (wantGpu) {
            tfm_flare_gpu::Parameters gpu;
            gpu.srcRect = frame;
            gpu.outputRect = outputRect;
            gpu.mode = params.mode;
            gpu.threshold = float(params.threshold);
            gpu.length = float(params.length);
            gpu.intensity = float(params.intensity);
            gpu.tintShift = float(params.tintShift);
            gpu.decay = float(params.decay);
            gpu.aspect = float(params.aspect);
            gpu.blend = float(params.blend);
            gpu.halo = params.halo;
            gpu.ghostStrength = float(params.ghostStrength);
            gpu.ghostSize = float(params.ghostSize);
            gpu.sources = sources;
            tfm::EncodedRgbaImage gpuOutput;
            QString reason, device;
            if (tfm_flare_gpu::renderFloat(source.copy(QRect(outputRect.topLeft()-srcRect.topLeft(),outputRect.size())), gpu, gpuOutput, reason, device,
                    [u] { return u && u->interrupted(); })) {
                if (u && u->interrupted()) return;
                if (tfm::writeEncodedImage(d, gpuOutput, outputRect)) {
                    tfm::reportBackend(id, QStringLiteral("gpu"), QString(), device);
                    if (u) u->setProgress(100);
                    return;
                }
            }
            if (u && u->interrupted()) return;
            tfm::reportBackend(id, QStringLiteral("cpu"), reason);
        } else {
            tfm::reportBackend(id, QStringLiteral("cpu"), QStringLiteral("CPU selected"));
        }
        auto output=source.copy(QRect(outputRect.topLeft()-srcRect.topLeft(),outputRect.size()));
        float *pixels=output.pixels.data();
        const auto sample=[&](int x,int y) {
            const float *p=source.pixels.constData()+4*(std::clamp(y,0,source.height-1)*source.width+std::clamp(x,0,source.width-1));
            return .2126*p[0]+.7152*p[1]+.0722*p[2];
        };
        tfm::parallelRows(output.height,[&](int y0,int y1) {
            for(int y=y0;y<y1;++y) {
                if(u && u->interrupted()) return;
                const double v=(outputRect.y()-frame.y()+y+0.5)/frame.height();
                for(int x=0;x<output.width;++x) {
                    const double nx=(outputRect.x()-frame.x()+x+0.5)/frame.width();
                    const auto glow=params.mode==tfm_flare_gpu::Mode::GhostFlare ? ghostFlare(nx,v,sources,params)
                        : params.mode==tfm_flare_gpu::Mode::Anamorphic ? anamorphicStreak(nx,v,sources,params)
                        : lightRays(nx,v,source.width,source.height,sample,sources,params);
                    auto *p=pixels+4*(y*output.width+x);
                    const double colour[]={glow.r,glow.g,glow.b};
                    for(int c=0;c<3;++c)
                        p[c]=float(p[c]+(1.0-std::clamp(double(p[c]),0.0,1.0))*std::clamp(colour[c],0.0,1.0)*params.blend);
                }
            }
        });
        if(u && u->interrupted()) return;
        const bool written=tfm::writeEncodedImage(d,output,outputRect);
        if (!written) {
            tfm::reportBackend(id, QStringLiteral("cpu"),
                QStringLiteral("Float output conversion failed; pixels unchanged"));
        }
        if(written && u) u->setProgress(100);
        return;
    }
    const auto source = tfm::readImage(pristine, srcRect, params.optics.legacyChannels);
    if (source.isNull()) return;
    const auto writeOutput = [&](const QImage &image) {
        tfm::writeImage(d, image, outputRect, params.optics.legacyChannels);
    };
    const auto sources = prepareSources(source);
    const QRect tile(outputRect.topLeft()-srcRect.topLeft(),outputRect.size());
    const auto base = tile == source.rect() ? source : source.copy(tile);
    if (sources.isEmpty() || cancelled()) return;

    if (tfm::gpuRequested(id, qint64(srcRect.width()) * srcRect.height())) {
        tfm_flare_gpu::Parameters gpu;
        gpu.srcRect = frame;
        gpu.outputRect = outputRect;
        gpu.mode = params.mode;
        gpu.threshold = float(params.threshold);
        gpu.length = float(params.length);
        gpu.intensity = float(params.intensity);
        gpu.tintShift = float(params.tintShift);
        gpu.decay = float(params.decay);
        gpu.aspect = float(params.aspect);
        gpu.blend = float(params.blend);
        gpu.halo = params.halo;
        gpu.ghostStrength = float(params.ghostStrength);
        gpu.ghostSize = float(params.ghostSize);
        gpu.sources = sources;
        QImage gpuOutput;
        QString reason, device;
        if (tfm_flare_gpu::render(base, gpu, gpuOutput, reason, device, [u] { return u && u->interrupted(); })) {
            if(u && u->interrupted()) return;
            writeOutput(gpuOutput);
            tfm::reportBackend(id, QStringLiteral("gpu"), QString(), device);
            if (u) u->setProgress(100);
            return;
        }
        if(u && u->interrupted()) return;
        tfm::reportBackend(id, QStringLiteral("cpu"), reason);
    } else {
        tfm::reportBackend(id, QStringLiteral("cpu"), QStringLiteral("CPU selected"));
    }

    QImage current(outputRect.size(), QImage::Format_ARGB32);
    tfm::parallelRows(current.height(), [&](int y0, int y1) {
        flareBand(current, base, frame, outputRect, y0, y1, sources, params);
    });
    if(u && u->interrupted()) return;
    writeOutput(current);
    if (u) u->setProgress(100);
}

FlareParams readCommon(const KisFilterConfigurationSP c, tfm_flare_gpu::Mode mode,
                       double defaultLength, double defaultIntensity,
                       double defaultTint, double defaultDecay,
                       double defaultAspect, double defaultBlend)
{
    FlareParams p;
    p.mode = mode;
    p.threshold = std::clamp(c ? c->getDouble("threshold", 0.85) : 0.85, 0.0, 1.0);
    p.length = std::clamp(c ? c->getDouble("length", defaultLength) : defaultLength, 0.001, 1.0);
    p.intensity = std::clamp(c ? c->getDouble("intensity", defaultIntensity) : defaultIntensity, 0.0, 4.0);
    p.tintShift = std::clamp(c ? c->getDouble("tint", defaultTint) : defaultTint, 0.0, 1.0);
    p.decay = std::clamp(c ? c->getDouble("decay", defaultDecay) : defaultDecay, 0.05, 6.0);
    p.aspect = std::clamp(c ? c->getDouble("aspect", defaultAspect) : defaultAspect, 0.002, 0.5);
    p.blend = std::clamp(c ? c->getDouble("blend", defaultBlend) : defaultBlend, 0.0, 1.0);
    p.maxSources = int(std::clamp(c ? c->getDouble("sources", 1.0) : 1.0, 1.0, 8.0));
    if (mode == tfm_flare_gpu::Mode::GhostFlare && c) {
        p.coreStrength = std::clamp(c->getDouble("core_glow", 1), 0., 3.);
        p.veilStrength = std::clamp(c->getDouble("outer_glow", 1), 0., 3.);
        p.haloStrength = std::clamp(c->getDouble("halo_strength", 1), 0.0, 4.0);
        p.ghostStrength = std::clamp(c->getDouble("ghost_strength", 1), 0.0, 4.0);
        p.haloStyle = tfm_flare::haloStyle(c->getString("halo_style"));
        p.haloSize = std::clamp(c->getDouble("halo_size", 1), 0.1, 4.0);
        p.ghostSize = std::clamp(c->getDouble("ghost_size", 1), 0.1, 4.0);
        p.optics.model = tfm_flare::lensModel(c->getString("lens_model"));
        p.optics.edgeFalloff = std::clamp(c->getDouble("edge_falloff", 0.), 0., 1.);
        p.optics.fStop = std::clamp(c->getDouble("f_stop", 2.8), 1.4, 16.);
        p.optics.starStrength = std::clamp(c->getDouble("star_strength", 0), 0., 4.);
        p.optics.blades = std::clamp(qRound(c->getDouble("aperture_blades", 6)), 3, 11);
        p.optics.bladeRotation = std::clamp(c->getDouble("blade_rotation", 0), 0., 180.);
        p.optics.glowEnabled = c->getBool("glow_enabled", true);
        p.optics.ringsEnabled = c->getBool("rings_enabled", true);
        p.optics.streakEnabled = c->getBool("streak_enabled", true);
        p.optics.extraRingMask = c->getInt("extra_ring_mask", 0) & 511;
        if (!c->getBool("ghosts_enabled", true)) p.ghostStrength = 0;
        if (!c->getBool("star_enabled", true)) p.optics.starStrength = 0;
        p.optics.strength = p.ghostStrength;
        p.optics.size = p.ghostSize;
        p.optics.spread = p.length / .35;
        p.optics.count = int(p.decay);
        p.optics.tint = p.tintShift;
        for (const auto &point : manualLights(c))
            p.lights.append({float(point.x()), float(point.y()), 1.0f, 0.075f});
    }
    return p;
}

} // namespace

// ---------------------------------------------------------------- Lens Flare

KisFilterLensFlare::KisFilterLensFlare()
    : KisFilter(id(), FiltersCategoryArtisticId, i18n("&Lens Flare..."))
{
    setSupportsAdjustmentLayers(true);
    setColorSpaceIndependence(FULLY_INDEPENDENT);
    setSupportsThreading(false);
}

KisFilterConfigurationSP KisFilterLensFlare::factoryConfiguration(KisResourcesInterfaceSP resources) const
{
    return new TfmFlareConfiguration(resources);
}

KisFilterConfigurationSP KisFilterLensFlare::defaultConfiguration(KisResourcesInterfaceSP r) const
{
    auto c = factoryConfiguration(r);

    tfm::applyBuiltinDefaults(id().id(), c);
    tfm::applyFilterDefaults(id().id(), c);
    return c;
}

QRect KisFilterLensFlare::neededRect(const QRect &rect, const KisFilterConfigurationSP config, int lod) const
{
    return rect.isEmpty() ? rect : rect.united(flareFrame(config, lod));
}

QRect KisFilterLensFlare::changedRect(const QRect &rect, const KisFilterConfigurationSP config, int lod) const
{
    return neededRect(rect, config, lod);
}

KisConfigWidget *KisFilterLensFlare::createConfigurationWidget(QWidget *p, const KisPaintDeviceSP device, bool) const
{
    return new LensFlareWidget(id().id(), {
        {"threshold", i18n("Threshold"), 0.0, 1.0, 0.85, 0.01, 2},
        {"edge_falloff", tfm::uiText(i18n("Edge light falloff"), "边缘光线衰减"), 0, 1, 0, .01, 2},
        {"f_stop", i18n("Aperture (f-stop)"), 1.4, 16., 2.8, .1, 1},
        {"halo_strength", i18n("Halo Strength"), 0, 4, 1, .05, 2},
        {"core_glow", i18n("Core Glow"), 0, 3, 1, .05, 2},
        {"outer_glow", i18n("Outer Glow"), 0, 3, 1, .05, 2},
        {"halo_size", i18n("Halo Size"), .1, 4, 1, .05, 2},
        {"ghost_strength", i18n("Ghost Strength"), 0, 4, 1, .05, 2},
        {"ghost_size", i18n("Ghost Size"), .1, 4, 1, .05, 2},
        {"length", i18n("Spread"), 0.01, 1.0, 0.35, 0.01, 2},
        {"decay", i18n("Ghost Count"), 1.0, 6.0, 3.0, 1.0, 0},
        {"star_strength", i18n("Starburst Strength"), 0, 4, 0, .05, 2},
        {"aperture_blades", i18n("Aperture Blades"), 3, 11, 6, 1, 0},
        {"blade_rotation", i18n("Starburst Rotation (degrees)"), 0, 180, 0, 1, 0},
        {"intensity", i18n("Intensity"), 0.0, 4.0, 1.0, 0.05, 2},
        {"tint", i18n("Dispersion"), 0.0, 1.0, 1.0, 0.01, 2},
        {"sources", i18n("Light Sources"), 1.0, 8.0, 1.0, 1.0, 0},
        {"blend", i18n("Blend"), 0.0, 1.0, 1.0, 0.01, 2},
    }, p, device);
}

void KisFilterLensFlare::processImpl(KisPaintDeviceSP d, const QRect &r,
                                    const KisFilterConfigurationSP c, KoUpdater *u) const
{
    runFlare(d, r, c, u,
             readCommon(c, tfm_flare_gpu::Mode::GhostFlare, 0.35, 1.0, 1.0, 3.0, 0.02, 1.0),
             id().id());
}

// ---------------------------------------------------------- Anamorphic Flare

KisFilterAnamorphicFlare::KisFilterAnamorphicFlare()
    : KisFilter(id(), FiltersCategoryArtisticId, i18n("&Anamorphic Flare..."))
{
    setSupportsAdjustmentLayers(true);
    setColorSpaceIndependence(FULLY_INDEPENDENT);
    setSupportsThreading(false);
}

KisFilterConfigurationSP KisFilterAnamorphicFlare::defaultConfiguration(KisResourcesInterfaceSP r) const
{
    auto c = factoryConfiguration(r);

    tfm::applyBuiltinDefaults(id().id(), c);
    tfm::applyFilterDefaults(id().id(), c);
    return c;
}

namespace {
class StreakWidget final : public TfmFilterWidget
{
public:
    StreakWidget(const QString &id, QWidget *parent, QSize frame)
        : TfmFilterWidget(id, {
        {"center_x", i18n("Center X"), 0, 1, .5, .01, 4},
        {"center_y", i18n("Center Y"), 0, 1, .5, .01, 4},
        {"length", i18n("Streak Length"), 0.01, 1.0, 0.45, 0.01, 2},
        {"decay", i18n("Falloff"), 0.05, 2.0, 0.35, 0.01, 2},
        {"aspect", i18n("Thickness"), 0.002, 0.2, 0.012, 0.001, 3},
        {"intensity", i18n("Intensity"), 0.0, 4.0, 1.0, 0.05, 2},
        {"tint", i18n("Tint"), 0.0, 1.0, 1.0, 0.01, 2},
        {"blend", i18n("Blend"), 0.0, 1.0, 1.0, 0.01, 2},
    }, parent)
    {
        auto move = [this](QPointF offset) {
            { const QSignalBlocker blocker(this);
              parameterBox("center_x")->setValue(.5 + offset.x());
              parameterBox("center_y")->setValue(.5 + offset.y()); }
            emit sigConfigurationItemChanged();
        };
        auto *pad = new TfmCenterPad(frame, this, move);
        auto *reset = new QPushButton(i18n("Recenter"), this);
        reset->setAutoDefault(false);
        connect(reset, &QPushButton::clicked, this, [move]{ move({}); });
        auto *row = new QHBoxLayout;
        row->addWidget(pad,1); row->addWidget(reset);
        static_cast<QFormLayout *>(layout())->insertRow(0, i18n("Center"),row);
        for (auto axis : {"center_x", "center_y"})
            connect(parameterBox(axis), QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this,pad]{
                pad->setOffset({parameterBox("center_x")->value()-.5, parameterBox("center_y")->value()-.5});
            });
    }
};
}
KisConfigWidget *KisFilterAnamorphicFlare::createConfigurationWidget(QWidget *p, const KisPaintDeviceSP device, bool) const
{
    return new StreakWidget(id().id(), p, device ? device->defaultBounds()->bounds().size() : QSize());
}

void KisFilterAnamorphicFlare::processImpl(KisPaintDeviceSP d, const QRect &r,
                                          const KisFilterConfigurationSP c, KoUpdater *u) const
{
    runFlare(d, r, c, u,
             readCommon(c, tfm_flare_gpu::Mode::Anamorphic, 0.45, 1.0, 1.0, 0.35, 0.012, 1.0),
             id().id());
}
