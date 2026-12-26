#pragma once
#include "preferences_values.h"
#include <optional>

namespace mc2::options {
// Published before loading the map and cleared at teardown, outside simulation ticks.
// Only simulation readers see this snapshot. The options UI and config writer still see local values.
struct MatchSettings {
    long difficulty;
    bool unlimitedAmmo, cpuPhongRetire, realLos, aoeStyle;
    int cameraView;
    float cameraFov;
};
inline std::optional<MatchSettings> matchSettings;

inline long simulationDifficulty() {
    return matchSettings ? matchSettings->difficulty : runtimePreferences().GameDifficulty;
}
inline bool unlimitedAmmo() {
    return matchSettings ? matchSettings->unlimitedAmmo : runtimePreferences().useUnlimitedAmmo;
}
inline bool realLos(bool local) {
    return matchSettings ? matchSettings->realLos : local;
}
inline bool retireCpuPhong(bool local) {
    return matchSettings ? matchSettings->cpuPhongRetire : local;
}
} // namespace mc2::options
