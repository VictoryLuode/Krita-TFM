#pragma once

#include <QString>
#include <klocalizedstring.h>

namespace tfm_grain {
struct Preset {
    const char *id;
    const char *label;
    double amount;
    double size;
    int seed;
    bool monochrome;
};

inline constexpr Preset presets[] = {
    {"8mm_caffenol", I18N_NOOP("8 mm Caffenol"), .14, 2.5, 11, true},
    {"8mm_home_movie", I18N_NOOP("8 mm Home Movie"), .22, 1.8, 23, true},
    {"super_8", I18N_NOOP("Super 8 mm"), .18, 2.0, 17, true},
    {"16mm_broadcast", I18N_NOOP("16 mm Broadcast"), .12, 1.5, 31, false},
    {"16mm_indie_cinema", I18N_NOOP("16 mm Indie Cinema"), .10, 1.2, 47, false},
    {"35mm_portra_400", I18N_NOOP("35 mm Portra 400"), .08, 1.0, 61, false},
    {"super_35", I18N_NOOP("Super 35 mm"), .06, .9, 73, false},
    {"70mm_cinema", I18N_NOOP("70 mm Cinema"), .035, .7, 89, false},
    {"kodak_ektar_100", I18N_NOOP("Kodak Ektar 100"), .045, .6, 103, false},
    {"kodak_gold_200", I18N_NOOP("Kodak Gold 200"), .105, 1.1, 127, false},
    {"kodak_ultramax_400", I18N_NOOP("Kodak UltraMax 400"), .155, 1.4, 149, false},
    {"kodak_portra_800", I18N_NOOP("Kodak Portra 800"), .13, 1.7, 173, false},
    {"ilford_pan_f_plus_50", I18N_NOOP("Ilford Pan F Plus 50"), .055, .7, 197, true},
    {"kodak_tri_x_400", I18N_NOOP("Kodak Tri-X 400"), .19, 1.6, 211, true},
    {"ilford_hp5_plus_400", I18N_NOOP("Ilford HP5 Plus 400"), .15, 1.9, 233, true},
    {"ilford_delta_3200", I18N_NOOP("Ilford Delta 3200"), .29, 2.8, 251, true},
};

inline Preset presetFor(const QString &id)
{
    for (const auto &preset : presets) {
        if (id == QLatin1String(preset.id)) return preset;
    }
    return {"custom", I18N_NOOP("Custom"), .18, 2.0, 17, true};
}
} // namespace tfm_grain
