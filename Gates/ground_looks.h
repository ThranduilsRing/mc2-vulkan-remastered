#pragma once
#include <atomic>
#include <string>
#include <string_view>
#include "render_options.h"
#include "own/MC2_AIRFIELD_WORN.h"
#include "own/MC2_SNOW_LOOK.h"
#include "own/MC2_TERRAIN_STONES.h"
#include "../RenderCore/CurrentMission.h"   // canopy::currentMission
namespace mc2::options {
// The snow maps that were looked at (campaign, saved game and quick start all set the mission name).
inline bool snowMap() { const auto& m = canopy::currentMission; return m == "mc2_15" || m == "mc2_18" || m == "mc2_20"; }
// Weak cards (leanGround) get these looks only where the switch is set to on by hand.
inline bool snowLook() { return gate::get<"MC2_SNOW_LOOK">() && (!leanGround() || gate::state<"MC2_SNOW_LOOK">() == gate::Tri::On); }
// What a mission load reads from disk. It does not ask for the Rendering budget: that can be raised inside the mission, and the island is
// then rebuilt from the layers in memory.
inline bool loadSnowLayers() { return snowMap() && gate::get<"MC2_SNOW_LOOK">() && (!leanDevice() || gate::state<"MC2_SNOW_LOOK">() == gate::Tri::On); }
inline bool loadEarthLayers() { return (current().groundRockLook & 1024) != 0 && (current().groundRockExplicit || !leanDevice()); }
inline bool loadWornLook() { return gate::get<"MC2_AIRFIELD_WORN">() && (!leanDevice() || gate::state<"MC2_AIRFIELD_WORN">() == gate::Tri::On); }
inline bool loadForestLayers() { return (current().groundRockLook & 32768) != 0 && (current().groundRockExplicit || !leanDevice()); }
inline bool loadSnowMeltLayer() { return loadSnowLayers() && (current().groundRockLook & 262144) != 0 && (current().groundRockExplicit || !leanDevice()); }
// Session-only test override of wornLook() (-1 none, 0 off, 1 on); a plain variable, never a preference field, so no saved text carries it.
inline int g_wornOverride = -1;
inline bool wornLook() {
    if (g_wornOverride >= 0) return g_wornOverride == 1;
    return gate::get<"MC2_AIRFIELD_WORN">() && (!leanGround() || gate::state<"MC2_AIRFIELD_WORN">() == gate::Tri::On);
}
inline bool stonesLook() { return gate::get<"MC2_TERRAIN_STONES">() && (!leanGround() || gate::state<"MC2_TERRAIN_STONES">() == gate::Tri::On); }
inline constexpr int kRoadAsphalt = 1048576;
inline bool loadRoadLayers() { return (current().groundRockLook & kRoadAsphalt) != 0 && !leanDevice(); }
inline bool roadLook() { return loadRoadLayers() && !lowCost(); }

// Test channel: the one costly look that can be switched while the game runs, a fixed table of one name.
namespace tunelook {
inline constexpr const char* kTable[] = {"worn"};
enum class Result { Ok, Pending, Latched, Blocked, Unready };
// Distinct frames the rebuilt ground must still be drawn on its settled pipeline before the new look is on screen; the terrain draw counts it down.
inline std::atomic<int> g_awaitFrames{0};
inline constexpr int kSettleFrames = 4;
inline std::atomic<int> g_awaitCap{0};   // drawn frames after which the wait ends whatever the pipeline does
inline constexpr int kCapFrames = 600;
inline std::atomic<bool> g_awaitExpired{false};   // the cap ended the wait: the ground never became ready, so no ok is given
inline bool known(std::string_view name) {
    for (const char* n : kTable) if (detail::equalsNoCase(name, n)) return true;
    return false;
}
// Ok: the look is applied and drawn. Pending: the ground is rebuilding, ask again. Unready: it did not finish within the cap. Latched and Blocked change nothing.
inline Result prepare(std::string_view name, std::string_view value) {
    if (!known(name)) return Result::Blocked;
    value = detail::trim(value);
    const bool restore = detail::equalsNoCase(value, "default");
    if (!restore && value != "0" && value != "1") return Result::Blocked;
    if (value == "1" && !loadWornLook()) return Result::Latched;   // the layers were never loaded
    const bool before = wornLook();
    g_wornOverride = restore ? -1 : (value == "1" ? 1 : 0);
    if (wornLook() != before) { g_awaitCap = kCapFrames; g_awaitFrames = kSettleFrames; g_awaitExpired = false; }
    return g_awaitFrames > 0 ? Result::Pending : g_awaitExpired ? Result::Unready : Result::Ok;
}
// What the game reads after the change.
inline std::string effective(std::string_view name) {
    return known(name) && wornLook() ? "1" : "0";
}
}  // namespace tunelook
}
