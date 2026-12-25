#pragma once

#include "bloom_algorithm.h"
#include "tfm_flare_optics.h"
#include "tfm_processing.h"
#include <QVector4D>
#include <type_traits>

namespace tfm_flare {

inline QVector4D pixel(const QImage &image, int x, int y)
{
    const QRgb p = reinterpret_cast<const QRgb *>(image.constScanLine(y))[x];
    return QVector4D(qRed(p), qGreen(p), qBlue(p), qAlpha(p)) / 255.f;
}

inline QVector4D pixel(const tfm::EncodedRgbaImage &image, int x, int y)
{
    const float *p = image.pixels.constData() + 4 * (y * image.width + x);
    return {p[0], p[1], p[2], p[3]};
}

enum class HaloStyle { Soft, Single, Double, Prism, Hex, Arc, Rainbow, Sweep, Twin, Crescent };
inline int ringBit(HaloStyle style)
{
    return style == HaloStyle::Soft ? 0 : 1 << (int(style) - 1);
}

inline HaloStyle haloStyle(const QString &id)
{
    if (id == QLatin1String("single")) return HaloStyle::Single;
    if (id == QLatin1String("double")) return HaloStyle::Double;
    if (id == QLatin1String("prism")) return HaloStyle::Prism;
    if (id == QLatin1String("hex")) return HaloStyle::Hex;
    if (id == QLatin1String("arc")) return HaloStyle::Arc;
    if (id == QLatin1String("vintage_rainbow")) return HaloStyle::Rainbow;
    if (id == QLatin1String("vintage_sweep")) return HaloStyle::Sweep;
    if (id == QLatin1String("vintage_twin")) return HaloStyle::Twin;
    if (id == QLatin1String("vintage_crescent")) return HaloStyle::Crescent;
    return HaloStyle::Soft;
}

struct Island {
    double weight = 0, x = 0, y = 0;
    double xx = 0, yy = 0, xy = 0;
    tfm::bloom::Light color, fringeColor;
    double fringeWeight = 0;
    float peak = 0;
    bool selected = false;
};

struct RingProfile {
    double radius, shift, width, separation, coverage, secondary;
    tfm::bloom::Light coating;
};

inline const RingProfile *vintageRing(HaloStyle style)
{
    static constexpr RingProfile rainbow{.17,.12,.048,.095,.72,0., {1.,.94,1.}};
    static constexpr RingProfile sweep{.41,.83,.060,.115,.03,0., {1.,.86,.69}};
    static constexpr RingProfile twin{.23,.40,.036,.060,.42,.60, {.96,.88,1.}};
    static constexpr RingProfile crescent{.29,.60,.099,-.102,.01,0., {1.,.58,.89}};
    switch (style) {
    case HaloStyle::Rainbow: return &rainbow;
    case HaloStyle::Sweep: return &sweep;
    case HaloStyle::Twin: return &twin;
    case HaloStyle::Crescent: return &crescent;
    default: return nullptr;
    }
}

// Approximate the dispersed rim of an off-axis pupil reflection. Widen the
// rim for extended emitters and reduce its contrast as the iris closes.
inline void addVintageRing(tfm_flare_gpu::HaloMap &map, const Island &lamp, const RingProfile &profile,
                           const Optics &optics, double size, double strength, bool swapped)
{
    const double sx = lamp.x / lamp.weight, sy = lamp.y / lamp.weight;
    const double ax = map.width * .5 - sx, ay = map.height * .5 - sy;
    const double axis = std::hypot(ax, ay);
    const double field = std::min(1., 2. * axis / std::hypot(map.width, map.height));
    const double extent = std::sqrt(std::max(0., (lamp.xx + lamp.yy) / lamp.weight - sx*sx - sy*sy));
    const double unit = std::min(map.width, map.height);
    const double radius = std::max(2., size * unit * profile.radius * (.68 + 1.35 * field));
    const double width = std::max(.8, std::hypot(radius * profile.width, .42 * extent));
    const double cx = sx + ax * profile.shift, cy = sy + ay * profile.shift;
    const double split = profile.separation * optics.tint;
    const double reach = radius * (1. + std::abs(split)) + 4.5 * width;
    const double aperture = 1. / (1. + .14 * (optics.fStop * optics.fStop - 1.96));
    const double flux = -std::expm1(-150. * std::sqrt(lamp.weight / (double(map.width)*map.height)));
    const auto incident = lamp.color * (strength * aperture * flux * .88 / lamp.weight);
    const auto coating = profile.coating * optics.tint + tfm::bloom::Light{1.,1.,1.} * (1. - optics.tint);
    const int left = std::max(0, int(std::floor(cx - reach))), right = std::min(map.width-1, int(std::ceil(cx + reach)));
    const int top = std::max(0, int(std::floor(cy - reach))), bottom = std::min(map.height-1, int(std::ceil(cy + reach)));
    float *pixels = map.rgb.data();
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            const double dx = x + .5 - cx, dy = y + .5 - cy;
            const double d = std::hypot(dx,dy);
            const double facing = (dx*ax + dy*ay) / (std::max(.5,d) * std::max(.5,axis));
            const double lobe = std::clamp(.5 + .5 * facing, 0., 1.);
            const double directional = profile.coverage + (1. - profile.coverage) * lobe*lobe*lobe;
            // On axis no side of the pupil is privileged.
            const double mask = 1. - std::min(1., field * 4.) * (1. - directional);
            const auto band = [&](double offset) {
                const double t = (d - radius * (1. + offset)) / width;
                double response = std::exp(-.5*t*t);
                if (profile.secondary > 0.) {
                    const double inner = (d - radius * (.71 - .6 * offset)) / (.85 * width);
                    response += profile.secondary * std::exp(-.5*inner*inner);
                }
                return mask * response;
            };
            const double red = coating.r * band(split), blue = coating.b * band(-split);
            float *p = pixels + 3 * (y * map.width + x);
            p[0] += float(incident.r * (swapped ? blue : red));
            p[1] += float(incident.g * coating.g * band(0.));
            p[2] += float(incident.b * (swapped ? red : blue));
        }
    }
}

// Fit the aperture to the direction of the luminous area. Circular emitters
// keep circular rings and elongated emitters stretch the aperture slightly.
inline void addAperture(tfm_flare_gpu::HaloMap &map, const Island &lamp, HaloStyle style,
                        double size, double strength)
{
    const double cx = lamp.x / lamp.weight, cy = lamp.y / lamp.weight;
    const double xx = std::max(0., lamp.xx / lamp.weight - cx*cx);
    const double yy = std::max(0., lamp.yy / lamp.weight - cy*cy);
    const double xy = lamp.xy / lamp.weight - cx*cy;
    const double angle = .5 * std::atan2(2*xy, xx-yy);
    const double cosine = std::cos(angle), sine = std::sin(angle);
    const double anisotropy = std::hypot(xx-yy, 2*xy) / (xx + yy + 1.);
    const double stretch = 1. + .42 * std::min(1., anisotropy);
    const double radius = std::max(2., size * (.11 * std::min(map.width, map.height) + .65 * std::sqrt(xx+yy)));
    const double support = radius * stretch * 1.5 + 4;
    const double width = std::max(.8, radius*.038);
    const auto color = lamp.color * (strength / lamp.weight);
    const int xmin = std::max(0, int(std::floor(cx-support)));
    const int xmax = std::min(map.width-1, int(std::ceil(cx+support)));
    const int ymin = std::max(0, int(std::floor(cy-support)));
    const int ymax = std::min(map.height-1, int(std::ceil(cy+support)));
    const double ax = map.width*.5-cx, ay = map.height*.5-cy;
    const double axis = std::hypot(ax,ay);
    float *pixels = map.rgb.data();
    for (int y=ymin; y<=ymax; ++y) {
        for (int x=xmin; x<=xmax; ++x) {
            const double dx = x+.5-cx, dy = y+.5-cy;
            const double u = (cosine*dx+sine*dy)/stretch;
            const double v = -sine*dx+cosine*dy;
            double d = std::hypot(u, v);
            if (style == HaloStyle::Hex)
                d = std::max(std::abs(v), .8660254*std::abs(u) + .5*std::abs(v));
            const auto band = [&](double position, double thickness) {
                const double t = (d-position*radius)/(width*thickness);
                return std::exp(-.5*t*t);
            };
            double r, g, b;
            if (style == HaloStyle::Prism) {
                r = band(1.09,1.25);
                g = band(1.,1.25);
                b = band(.91,1.25);
            } else {
                double light = .65*band(1.,1.) + .17*band(1.,2.8);
                if (style == HaloStyle::Double) light += .62*band(.70,.80);
                if (style == HaloStyle::Arc) {
                    const double facing = axis > .5 ? (dx*ax+dy*ay)/axis : -dy;
                    light *= std::pow(std::clamp(.5+.5*facing/std::max(.5,std::hypot(dx,dy)),0.,1.), 2.5);
                }
                r = g = b = light;
            }
            float *out = pixels + 3*(y*map.width+x);
            out[0] += float(color.r*r);
            out[1] += float(color.g*g);
            out[2] += float(color.b*b);
        }
    }
}

// Convolve the selected RGB emitters with a two-sided exponential along
// each unique blade normal. Resampling each line once in and out keeps thin
// diagonal spikes sharp even far from the source.
inline void addStarburst(tfm_flare_gpu::HaloMap &map, const QVector<tfm::bloom::Light> &emission,
                         const Optics &lens, const std::function<bool()> &cancelled)
{
    using tfm::bloom::Light;
    constexpr double pi = 3.141592653589793;
    const int axes = lens.blades % 2 ? lens.blades : lens.blades / 2;
    const double stop = std::clamp(std::log2(lens.fStop / 1.4) / std::log2(16. / 1.4), 0., 1.);
    const double reach = std::max(1., std::min(map.width, map.height) * (.025 + .12 * stop));
    const double energy = lens.starStrength * (.12 + 1.9 * stop * stop) / axes;
    float *out = map.rgb.data();
    for (int axis = 0; axis < axes; ++axis) {
        const double angle = lens.bladeRotation * pi / 180. + axis * pi / axes;
        const double dx = std::cos(angle), dy = std::sin(angle);
        const bool horizontal = std::abs(dx) >= std::abs(dy);
        const int length = horizontal ? map.width : map.height;
        const int breadth = horizontal ? map.height : map.width;
        const int along = horizontal ? 1 : map.width;
        const int across = horizontal ? map.width : 1;
        const double slope = horizontal ? dy / dx : dx / dy;
        const double decay = std::exp(-std::hypot(1., slope) / reach);
        const double gain = energy * (1. - decay) / (1. + decay);
        QVector<int> offset(length);
        QVector<double> fraction(length);
        QVector<Light> samples(length), forward(length);
        for (int i = 0; i < length; ++i) {
            offset[i] = int(std::floor(i * slope));
            fraction[i] = i * slope - offset[i];
        }
        const int first = -std::max(0, offset.last()) - 1;
        const int last = breadth - std::min(0, offset.last());
        for (int line = first; line < last; ++line) {
            if (cancelled()) return;
            Light incoming;
            for (int i = 0; i < length; ++i) {
                const int row = line + offset[i], index = i * along + row * across;
                const double f = fraction[i];
                Light sample;
                if (row >= 0 && row < breadth) sample = emission[index] * (1. - f);
                if (row >= -1 && row + 1 < breadth) sample = sample + emission[index + across] * f;
                samples[i] = sample;
                incoming = incoming * decay + sample;
                forward[i] = incoming;
            }
            Light backward;
            for (int i = length - 1; i >= 0; --i) {
                const int row = line + offset[i], index = i * along + row * across;
                const Light light = (forward[i] + backward) * gain;
                const auto deposit = [&](int pixel, double weight) {
                    out[3 * pixel] += float(light.r * weight);
                    out[3 * pixel + 1] += float(light.g * weight);
                    out[3 * pixel + 2] += float(light.b * weight);
                };
                if (row >= 0 && row < breadth) deposit(index, 1. - fraction[i]);
                if (row >= -1 && row + 1 < breadth) deposit(index + across, fraction[i]);
                backward = (backward + samples[i]) * decay;
            }
        }
    }
}

// A cylindrical reflection spreads the actual emitting pixels along each
// scanline. Normalize the two-sided kernel before applying coating response.
inline void addCylindricalStreak(tfm_flare_gpu::HaloMap &map, const QVector<tfm::bloom::Light> &emission,
                                const LensResponse &lens, double size, double strength, double tint,
                                const std::function<bool()> &cancelled)
{
    using tfm::bloom::Light;
    const double reach = std::max(1., std::min(map.width, map.height) * lens.streakLength * size);
    const double decay = std::exp(-1. / reach);
    const double gain = strength * lens.streakGain * (1. - decay) / (1. + decay);
    const Light coating = (lens.streakTint * tint + Light{1.,1.,1.} * (1. - tint)) * gain;
    QVector<Light> forward(map.width);
    for (int y = 0; y < map.height; ++y) {
        if (cancelled()) return;
        const Light *row = emission.constData() + y * map.width;
        float *out = map.rgb.data() + 3 * y * map.width;
        Light left, right;
        for (int x = 0; x < map.width; ++x) {
            left = left * decay + row[x];
            forward[x] = left;
        }
        for (int x = map.width - 1; x >= 0; --x) {
            const Light both = forward[x] + right;
            out[3*x] += float(both.r * coating.r);
            out[3*x+1] += float(both.g * coating.g);
            out[3*x+2] += float(both.b * coating.b);
            right = (right + row[x]) * decay;
        }
    }
}

// Extract above-threshold RGB before reducing resolution so thin lamps survive.
// Label connected highlights once, then diffuse only the selected components.
template <typename Image>
void prepareLights(const Image &image, QSize frame, double threshold, double radius, HaloStyle style,
                   double strength, double coreStrength, double outerStrength, const Optics &optics, int limit, QVector<tfm_flare_gpu::FlareSource> &lights,
                   tfm_flare_gpu::HaloMap &halo, const std::function<bool()> &cancelled)
{
    using tfm::bloom::Light;
    const double scale = std::min(1., 640. / std::max(frame.width(), frame.height()));
    const int w = std::max(1, qRound(frame.width() * scale));
    const int h = std::max(1, qRound(frame.height() * scale));
    QVector<Light> emission(w * h);
    QVector<float> peaks(w * h);
    for (int y = 0; y < h; ++y) {
        if (cancelled()) return;
        const int top = qint64(y) * frame.height() / h;
        const int bottom = qint64(y + 1) * frame.height() / h;
        for (int x = 0; x < w; ++x) {
            const int left = qint64(x) * frame.width() / w;
            const int right = qint64(x + 1) * frame.width() / w;
            Light sum;
            float peak = 0;
            for (int py = top; py < bottom; ++py) {
                for (int px = left; px < right; ++px) {
                    const auto p = pixel(image, px, py);
                    const double value = std::max({p.x(), p.y(), p.z()}) * std::clamp(p.w(), 0.f, 1.f);
                    if (value <= threshold) continue;
                    const double gain = std::min(1., (value - threshold) / std::max(.01, 1. - threshold));
                    sum = sum + Light{p.x(), p.y(), p.z()} * (gain * p.w());
                    peak = std::max(peak, float(value));
                }
            }
            // Off-axis transmission. Use the whole optical frame, never tile coordinates.
            const double dx = (x + .5) * 2. / w - 1.;
            const double dy = (y + .5) * 2. / h - 1.;
            const double cos2 = 1. / (1. + .5 * (dx*dx + dy*dy));
            sum = sum * (1. - optics.edgeFalloff * (1. - cos2*cos2));
            emission[y*w+x] = sum * (1. / (double(right-left) * (bottom-top)));
            peaks[y*w+x] = peak;
        }
    }

    QVector<Island> islands;
    QVector<int> labels(w*h, -1), queue;
    for (int start = 0; start < peaks.size(); ++start) {
        if (!peaks[start] || labels[start] >= 0) continue;
        Island island;
        queue.clear();
        queue.append(start);
        labels[start] = islands.size();
        for (int k = 0; k < queue.size(); ++k) {
            const int i = queue[k], x = i % w, y = i / w;
            const auto &rgb = emission[i];
            const double energy = std::max({rgb.r, rgb.g, rgb.b});
            island.weight += energy;
            island.x += (x + .5) * energy;
            island.y += (y + .5) * energy;
            island.xx += (x+.5)*(x+.5)*energy;
            island.yy += (y+.5)*(y+.5)*energy;
            island.xy += (x+.5)*(y+.5)*energy;
            island.color = island.color + rgb;
            island.peak = std::max(island.peak, peaks[i]);
            for (int ny = std::max(0, y-1); ny <= std::min(h-1, y+1); ++ny) {
                for (int nx = std::max(0, x-1); nx <= std::min(w-1, x+1); ++nx) {
                    const int n = ny*w+nx;
                    if (labels[n] >= 0 || !peaks[n]) continue;
                    labels[n] = islands.size();
                    queue.append(n);
                }
            }
        }
        islands.append(island);
    }
    if (lights.isEmpty()) {
        QVector<int> order;
        for (int i = 0; i < islands.size(); ++i) order.append(i);
        const int count = std::min(limit, order.size());
        std::partial_sort(order.begin(), order.begin()+count, order.end(), [&](int a, int b) {
            if (islands[a].peak != islands[b].peak) return islands[a].peak > islands[b].peak;
            if (islands[a].weight != islands[b].weight) return islands[a].weight > islands[b].weight;
            return a < b;
        });
        for (int i = 0; i < count; ++i) {
            auto &island = islands[order[i]];
            island.selected = true;
            const float gain = std::min(1., (island.peak-threshold) / std::max(.01, 1.-threshold));
            lights.append({float(island.x / (island.weight*w)), float(island.y / (island.weight*h)),
                           gain, .045f + .05f * gain});
        }
    } else {
        const int snap = std::max(2, qRound(.02 * std::min(w, h)));
        for (const auto &light : lights) {
            const int cx = std::clamp(int(light.x*w), 0, w-1);
            const int cy = std::clamp(int(light.y*h), 0, h-1);
            int best = -1, distance = snap*snap + 1;
            for (int y = std::max(0, cy-snap); y <= std::min(h-1, cy+snap); ++y) {
                for (int x = std::max(0, cx-snap); x <= std::min(w-1, cx+snap); ++x) {
                    const int d = (x-cx)*(x-cx) + (y-cy)*(y-cy);
                    if (d < distance && labels[y*w+x] >= 0) {
                        best = labels[y*w+x];
                        distance = d;
                    }
                }
            }
            if (best >= 0) islands[best].selected = true;
        }
    }
    const bool reflections = optics.model != LensModel::Classic && optics.strength > 0;
    if ((strength <= 0 && !reflections && optics.starStrength <= 0) || std::none_of(islands.cbegin(), islands.cend(), [](const Island &i){ return i.selected; })) return;
    for (int i = 0; i < emission.size(); ++i)
        if (labels[i] < 0 || !islands[labels[i]].selected) emission[i] = {};

    // For clipped SDR lamp cores, recover a restrained tint from the still-bright
    // colored fringe touching their boundary. Dark background is excluded.
    if (optics.model != LensModel::Classic) {
        for (int y = 0; y < h; ++y) {
            if (cancelled()) return;
            for (int x = 0; x < w; ++x) {
                const int idx = y*w+x, label = labels[idx];
                if (label < 0 || !islands[label].selected || peaks[idx] < .97f) continue;
                auto &island = islands[label];
                for (const QPoint offset : {QPoint(-1,0), QPoint(1,0), QPoint(0,-1), QPoint(0,1)}) {
                    const int nx = x+offset.x(), ny = y+offset.y();
                    if (nx<0 || nx>=w || ny<0 || ny>=h || labels[ny*w+nx]>=0) continue;
                    const auto px = pixel(image, int((nx+.5)*frame.width()/w), int((ny+.5)*frame.height()/h));
                    const double peak = std::max({px.x(),px.y(),px.z()});
                    if (peak < .48 || px.w() < .5 || peak <= 0) continue;
                    const double saturation = 1. - std::min({px.x(),px.y(),px.z()})/peak;
                    const double weight = saturation*peak*px.w();
                    island.fringeWeight += weight;
                    island.fringeColor = island.fringeColor + Light{px.x(),px.y(),px.z()}*(weight/peak);
                }
            }
        }
        for (int i=0; i<emission.size(); ++i) {
            if (labels[i]<0) continue;
            auto &lamp = islands[labels[i]];
            if (!lamp.selected || lamp.fringeWeight<=0 || peaks[i]<.97f) continue;
            auto &rgb = emission[i];
            const double hi = std::max({rgb.r,rgb.g,rgb.b});
            const double lo = std::min({rgb.r,rgb.g,rgb.b});
            if (hi<=0 || lo < .87*hi) continue;
            const double mix = .62*std::clamp((lo/hi-.87)/.13,0.,1.) * std::min(1.,lamp.fringeWeight/3.);
            const auto tinted = rgb*(1.-mix) + lamp.fringeColor*(hi*mix/lamp.fringeWeight);
            lamp.color = lamp.color + (tinted-rgb);
            rgb = tinted;
        }
    }

    halo.width = w;
    halo.height = h;
    halo.rgb.fill(0.f, w*h*3);
    if (optics.starStrength > 0) addStarburst(halo, emission, optics, cancelled);
    if (reflections) {
        for (const auto &island : islands) {
            if (cancelled()) return;
            if (!island.selected || island.weight <= 0) continue;
            const double cx = island.x/island.weight, cy = island.y/island.weight;
            const double extent = std::sqrt(std::max(0., (island.xx+island.yy)/island.weight-cx*cx-cy*cy));
            // An extended, overexposed light carries more energy than a single bright pixel.
            // Normalize coverage to frame area to keep the response similar across resolutions.
            const double area = island.weight / (double(w)*h);
            const double flux = (1.-std::exp(-std::sqrt(area)*135.)) *
                                std::clamp((island.peak-threshold)/std::max(.01,1.-threshold),0.,3.);
            renderReflections(halo, optics, cx, cy, extent, island.color*(flux/island.weight));
        }
    }
    if (strength <= 0) return;
    const auto response = lensResponse(optics.model);
    if (optics.streakEnabled && response.streakGain > 0 && outerStrength > 0)
        addCylindricalStreak(halo, emission, response, radius, strength * outerStrength, optics.tint, cancelled);
    QVector<Light> tmp(optics.glowEnabled ? w*h : 0);
    // Two box pairs per scale give a smooth core and wider falloff.
    constexpr double radii[] = {.006, .018, .046};
    constexpr double gains[] = {.8, 1.3, 1.8};
    const bool anamorphic = optics.model == LensModel::Anamorphic;
    const double horizontal[] = {1., 4., 6.};
    const double vertical[] = {1., .42, .26};
    for (int level = 0; optics.glowEnabled && level < 3; ++level) {
        if (cancelled()) return;
        const double base = std::min(w, h)*radius*radii[level]*response.diffusion;
        const int rx = std::max(1,qRound(base*(anamorphic ? horizontal[level] : 1.)));
        const int ry = std::max(1,qRound(base*(anamorphic ? vertical[level] : 1.)));
        for (int pass = 0; pass < 2; ++pass) {
            tfm::bloom::boxPass(emission, tmp, w, h, rx, true);
            tfm::bloom::boxPass(tmp, emission, w, h, ry, false);
        }
        const double component = level == 0 ? coreStrength : outerStrength;
        const double gain = component * gains[level] * strength * (level == 0 ? response.core : response.veil) * (style == HaloStyle::Soft ? 1. : .58);
        for (int i = 0; i < emission.size(); ++i) {
            halo.rgb[3*i] += float(emission[i].r * gain);
            halo.rgb[3*i+1] += float(emission[i].g * gain);
            halo.rgb[3*i+2] += float(emission[i].b * gain);
        }
    }
    const int mask = ringBit(style) | optics.extraRingMask;
    for (int n = int(HaloStyle::Single); optics.ringsEnabled && n <= int(HaloStyle::Crescent); ++n) {
        const auto selectedStyle = HaloStyle(n);
        if (!(mask & ringBit(selectedStyle))) continue;
        const auto *ring = vintageRing(selectedStyle);
        const bool swapped = std::is_same_v<Image, QImage> && optics.legacyChannels;
        for (const auto &island : islands) {
            if (cancelled()) return;
            if (!island.selected || island.weight <= 0) continue;
            const double gain = std::clamp((island.peak-threshold)/std::max(.01,1.-threshold), 0., 1.);
            if (ring)
                addVintageRing(halo, island, *ring, optics, radius, strength * gain, swapped);
            else
                addAperture(halo, island, selectedStyle, radius, strength * gain);
        }
    }
}

} // namespace tfm_flare
