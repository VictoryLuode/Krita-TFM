#pragma once
#include "bloom_algorithm.h"
#include "tfm_flare_gpu.h"

namespace tfm_flare {

enum class LensModel { Classic, Modern, Vintage, Anamorphic, CleanPrime, BluePrime, AmberScope, SilverScope };
inline bool usesCalibratedRgb(LensModel model)
{
    return model == LensModel::CleanPrime || model == LensModel::BluePrime ||
           model == LensModel::AmberScope || model == LensModel::SilverScope;
}
inline LensModel lensModel(const QString &name)
{
    if (name == QLatin1String("modern")) return LensModel::Modern;
    if (name == QLatin1String("vintage")) return LensModel::Vintage;
    if (name == QLatin1String("anamorphic")) return LensModel::Anamorphic;
    if (name == QLatin1String("clean_prime")) return LensModel::CleanPrime;
    if (name == QLatin1String("blue_prime")) return LensModel::BluePrime;
    if (name == QLatin1String("amber_scope")) return LensModel::AmberScope;
    if (name == QLatin1String("silver_scope")) return LensModel::SilverScope;
    return LensModel::Classic;
}

struct Optics {
    LensModel model = LensModel::Classic;
    double fStop = 2.8, size = 1, strength = 1, spread = 1, tint = 1;
    int count = 3;
    double starStrength = 0, bladeRotation = 0, edgeFalloff = 0;
    int blades = 6;
    bool glowEnabled = true, ringsEnabled = true, streakEnabled = true;
    int extraRingMask = 0;
    bool legacyChannels = false;
};

struct Reflection {
    double position, radius, gain, rim;
    tfm::bloom::Light coating;
};

// RGB transmission applies to the reflected light only. The incident colour
// and the user's dispersion setting continue to determine the visible hue.
struct LensResponse {
    double core = 1., veil = 1., diffusion = 1., squeeze = 1.;
    double streakLength = 0., streakGain = 0.;
    tfm::bloom::Light streakTint = {1., 1., 1.};
};

inline LensResponse lensResponse(LensModel model)
{
    switch (model) {
    case LensModel::CleanPrime: return {.58, .18, .76, 1.};
    case LensModel::BluePrime: return {.86, .40, 1.04, 1.};
    case LensModel::AmberScope: return {.86, .72, 1.12, .75, .115, 1.85, {1., .59, .17}};
    case LensModel::SilverScope: return {.76, .48, .88, .60, .20, 2.25, {1., .98, .95}};
    case LensModel::Anamorphic: return {1., 1., 1., .67};
    case LensModel::Vintage: return {1.5, 1.5, 1.55, 1.};
    default: return {};
    }
}

// Artist-authored paths in aperture space. Signed positions are measured from
// the optical axis as a fraction of the incident light's off-axis displacement.
inline const Reflection *reflectionPaths(LensModel model)
{
    static constexpr Reflection modern[] = {
        {-.65,.044,.19,.32,{.51,1.,.77}}, {.22,.085,.067,.54,{.75,.59,1.}},
        {-.19,.022,.14,.12,{.59,.82,1.}}, {.72,.035,.075,.15,{1.,.75,.54}},
        {-1.15,.10,.043,.70,{.75,1.,.44}}, {-.39,.012,.07,.12,{.48,.92,1.}}
    };
    static constexpr Reflection vintage[] = {
        {-.78,.069,.32,.38,{1.,.70,.38}}, {-.23,.12,.16,.72,{.85,.93,.47}},
        {.44,.042,.29,.22,{.66,.86,1.}}, {-.48,.022,.19,.28,{1.,.58,.42}},
        {1.12,.095,.13,.56,{1.,.75,.44}}, {.14,.028,.14,.20,{.73,1.,.67}}
    };
    static constexpr Reflection anamorphic[] = {
        {-.56,.063,.24,.40,{.45,.78,1.}}, {.29,.11,.11,.51,{.52,.68,1.}},
        {-.17,.036,.21,.17,{.74,.87,1.}}, {-.91,.029,.13,.32,{.46,.71,1.}},
        {.68,.076,.09,.60,{.66,.88,1.}}, {.13,.023,.16,.20,{1.,.73,.54}}
    };
    // Distinct pupil images for each family, ordered by visual prominence.
    // These are authored image-space approximations, not measured prescriptions.
    static constexpr Reflection clean[] = {
        {-.40,.029,.079,.20,{.61,.90,.78}}, {.19,.052,.033,.38,{.72,.66,.90}},
        {-.82,.016,.045,.16,{.69,.82,.94}}, {.56,.050,.024,.39,{.88,.73,.57}},
        {-.22,.020,.036,.20,{.69,.81,.66}}, {.91,.026,.020,.24,{.75,.69,.84}}
    };
    static constexpr Reflection blue[] = {
        {-.81,.085,.53,.65,{.24,.52,1.}}, {-.34,.038,.39,.34,{.35,.65,1.}},
        {.32,.116,.22,.72,{.34,.43,.98}}, {.68,.023,.22,.27,{.52,.77,1.}},
        {-.57,.026,.20,.41,{.45,.55,.96}}, {-.10,.056,.15,.30,{.32,.60,1.}}
    };
    static constexpr Reflection amber[] = {
        {-.62,.078,.42,.50,{1.,.63,.28}}, {.35,.099,.25,.60,{1.,.76,.46}},
        {-.29,.034,.35,.26,{1.,.57,.24}}, {-.96,.036,.22,.48,{.92,.70,.44}},
        {.75,.059,.20,.51,{1.,.82,.55}}, {.11,.021,.21,.29,{1.,.68,.46}}
    };
    static constexpr Reflection silver[] = {
        {-.48,.064,.33,.35,{.95,.98,1.}}, {-.93,.030,.29,.28,{.87,.93,1.}},
        {.18,.100,.16,.68,{1.,.98,.92}}, {.54,.048,.19,.43,{.91,.97,1.}},
        {-.15,.021,.20,.26,{1.,.97,.93}}, {-.71,.084,.14,.60,{.92,.98,1.}}
    };
    if (model == LensModel::CleanPrime) return clean;
    if (model == LensModel::BluePrime) return blue;
    if (model == LensModel::AmberScope) return amber;
    if (model == LensModel::SilverScope) return silver;
    if (model == LensModel::Vintage) return vintage;
    if (model == LensModel::Anamorphic) return anamorphic;
    return modern;
}

inline void renderReflections(tfm_flare_gpu::HaloMap &map, const Optics &lens, double sx, double sy,
                              double sourceExtent, tfm::bloom::Light incident)
{
    const double ax = sx - map.width*.5, ay = sy - map.height*.5;
    const double axis = std::hypot(ax,ay);
    const double dirX = axis > 1e-5 ? ax/axis : 1., dirY = axis > 1e-5 ? ay/axis : 0.;
    const double field = std::clamp(2.*axis/std::hypot(map.width,map.height),0.,1.);
    const double stop = std::clamp(std::log2(lens.fStop/1.4)/3.5,0.,1.);
    const double aperture = std::sqrt(2.8/lens.fStop);
    const int blades = lens.model == LensModel::Vintage ? 6 : 8;
    constexpr double pi = 3.141592653589793;
    const double sector = 2*pi/blades;
    const double unit = std::min(map.width,map.height);
    const auto *paths = reflectionPaths(lens.model);
    const double squeeze = lensResponse(lens.model).squeeze;
    float *pixels = map.rgb.data();
    for (int k=0; k<lens.count; ++k) {
        const auto &path = paths[k];
        const double position = path.position * lens.spread * (1. + .11*path.position*field*field);
        const double cx = map.width*.5+ax*position, cy = map.height*.5+ay*position;
        const double radius = std::max(1.25, unit*path.radius*lens.size*aperture);
        const double extent = radius*1.55/squeeze;
        const int left = std::max(0,int(std::floor(cx-extent))), right = std::min(map.width-1,int(std::ceil(cx+extent)));
        const int top = std::max(0,int(std::floor(cy-extent))), bottom = std::min(map.height-1,int(std::ceil(cy+extent)));
        const double softness = std::clamp(.14 + sourceExtent/(3.*radius) - .08*stop, .08,.48);
        const double gain = lens.strength * path.gain * (.45+.55*field) / (1.+.22*stop);
        const auto coating = path.coating*lens.tint + tfm::bloom::Light{1.,1.,1.}*(1.-lens.tint);
        for (int y=top; y<=bottom; ++y) {
            for (int x=left; x<=right; ++x) {
                const double dx = (x+.5-cx)/(radius*squeeze), dy = (y+.5-cy)*squeeze/radius;
                const double along = dx*dirX+dy*dirY, across = dy*dirX-dx*dirY;
                const double radial = std::hypot(dx,dy);
                const double theta = std::remainder(std::atan2(dy,dx)+.17,sector);
                const double iris = radial*(1.+stop*(std::cos(theta)/std::cos(sector*.5)-1.));
                // Project the entrance pupil against an offset lens barrel at oblique incidence.
                const double barrel = std::hypot(along+.58*field,across)/1.18;
                const double distance = std::max(iris,barrel);
                const double coverage = std::clamp((1.+softness-distance)/(2.*softness),0.,1.);
                if (coverage <= 0) continue;
                const double edge = (distance-.84)/(.10+.4*softness);
                const double energy = gain*coverage*((1.-path.rim)*(.62+.38*std::min(1.,radial)) + path.rim*std::exp(-.5*edge*edge));
                float *dst = pixels+3*(y*map.width+x);
                dst[0] += float(incident.r*coating.r*energy);
                dst[1] += float(incident.g*coating.g*energy);
                dst[2] += float(incident.b*coating.b*energy);
            }
        }
    }
}
} // namespace tfm_flare
