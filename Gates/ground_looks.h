#pragma once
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
inline bool wornLook() { return gate::get<"MC2_AIRFIELD_WORN">() && (!leanGround() || gate::state<"MC2_AIRFIELD_WORN">() == gate::Tri::On); }
inline bool stonesLook() { return gate::get<"MC2_TERRAIN_STONES">() && (!leanGround() || gate::state<"MC2_TERRAIN_STONES">() == gate::Tri::On); }
inline constexpr int kRoadAsphalt = 1048576;
inline bool loadRoadLayers() { return (current().groundRockLook & kRoadAsphalt) != 0 && !leanDevice(); }
inline bool roadLook() { return loadRoadLayers() && !lowCost(); }
}
