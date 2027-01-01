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
// Session-only test override of wornLook() (-1 none, 0 off, 1 on); lives in memory, never in the options text.
inline int g_wornOverride = -1;
inline bool wornLook() {
    if (g_wornOverride >= 0) return g_wornOverride == 1;
    return gate::get<"MC2_AIRFIELD_WORN">() && (!leanGround() || gate::state<"MC2_AIRFIELD_WORN">() == gate::Tri::On);
}
inline bool stonesLook() { return gate::get<"MC2_TERRAIN_STONES">() && (!leanGround() || gate::state<"MC2_TERRAIN_STONES">() == gate::Tri::On); }
inline constexpr int kRoadAsphalt = 1048576;
inline bool loadRoadLayers() { return (current().groundRockLook & kRoadAsphalt) != 0 && !leanDevice(); }
inline bool roadLook() { return loadRoadLayers() && !lowCost(); }

// Test channel: the few costly looks that can be switched while the game runs. A fixed table, session only: the values go through publish()
// like the graphics panel's edit and never into the preference draft, so no save or options.cfg text carries them.
namespace tunelook {
struct Entry { const char* name; const char* optionKey; };   // optionKey null: the worn override
inline constexpr Entry kTable[] = {
    {"worn", nullptr}, {"GroundRockLook", "GroundSlopeLook"}, {"ShadowQuality", "ShadowQuality"},
    {"Grass", "Grass"}, {"TerrainLadder", "TerrainLadder"}, {"RenderScale", "RenderScale"},
};
enum class Result { Ok, Latched, Blocked };
inline RenderOptions g_tuneBase;    // the value of each touched option before its first change
inline unsigned      g_tuneTouched = 0;
inline const Entry* findEntry(std::string_view name) {
    for (const Entry& e : kTable) if (detail::equalsNoCase(name, e.name)) return &e;
    return nullptr;
}
// What a mission load read from disk cannot be raised in the running game: a bit that needs layers and is not set now stays as it is.
inline bool needsLoad(const Entry& e, const RenderOptions& now, const RenderOptions& next) {
    const std::string_view k = e.optionKey ? e.optionKey : "";
    if (k == "GroundSlopeLook") return ((next.groundRockLook & ~now.groundRockLook) & (1024 | 32768 | 262144 | kRoadAsphalt)) != 0;
    if (k == "ShadowQuality") return (now.shadowQuality == 0) != (next.shadowQuality == 0);
    if (k == "Grass") return next.grass && !now.grass;
    if (k == "TerrainLadder") return (next.terrainLadder & ~now.terrainLadder) != 0;
    return false;
}
inline void copyField(RenderOptions& to, const RenderOptions& from, const Option& opt) {
    switch (opt.kind) {
    case Kind::Bool: to.*(opt.b) = from.*(opt.b); break;
    case Kind::Long: to.*(opt.l) = from.*(opt.l); break;
    default:         to.*(opt.f) = from.*(opt.f); break;
    }
}
// Decides one request. Ok: `next` holds the options to publish (worn: the override is already set). Latched or Blocked change nothing.
inline Result prepare(const RenderOptions& now, RenderOptions& next, std::string_view name, std::string_view value) {
    const Entry* e = findEntry(name);
    if (!e) return Result::Blocked;
    value = detail::trim(value);
    const bool restore = detail::equalsNoCase(value, "default");
    next = now;
    if (!e->optionKey) {
        if (restore) { g_wornOverride = -1; return Result::Ok; }
        if (value != "0" && value != "1") return Result::Blocked;
        if (value == "1" && !loadWornLook()) return Result::Latched;
        g_wornOverride = value == "1" ? 1 : 0;
        return Result::Ok;
    }
    const Option* opt = find(e->optionKey);
    if (!opt) return Result::Blocked;
    const unsigned bit = 1u << (e - kTable);
    if (restore) {
        if (g_tuneTouched & bit) { copyField(next, g_tuneBase, *opt); g_tuneTouched &= ~bit; }
        return Result::Ok;
    }
    if (setFromText(next, *opt, value) != Verdict::Ok) return Result::Blocked;
    if (needsLoad(*e, now, next)) return Result::Latched;
    if (!(g_tuneTouched & bit)) { copyField(g_tuneBase, now, *opt); g_tuneTouched |= bit; }
    return Result::Ok;
}
// What the game reads after the change.
inline std::string effective(std::string_view name) {
    const Entry* e = findEntry(name);
    if (!e) return "";
    if (!e->optionKey) return wornLook() ? "1" : "0";
    const std::string_view k = e->optionKey;
    if (k == "GroundSlopeLook") return std::to_string(groundLook());
    if (k == "ShadowQuality") return std::to_string(costShadowQuality());
    if (k == "Grass") return terrainLadder(2) ? "1" : "0";
    if (k == "TerrainLadder") { int v = 0; for (int b = 1; b <= 32; b <<= 1) if (terrainLadder(b)) v |= b; return std::to_string(v); }
    char buf[32];
    const auto r = std::to_chars(buf, buf + sizeof(buf), static_cast<float>(sceneScale(gate::get<"MC2_RENDER_SCALE">())));
    return std::string(buf, r.ptr);
}
}  // namespace tunelook
}
