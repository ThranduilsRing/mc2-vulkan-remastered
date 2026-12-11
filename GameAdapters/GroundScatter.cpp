// GameAdapters/GroundScatter.cpp
//
// VEGETATION-06.2: the GroundScatter boundary as a THIN FACADE over
// VegetationAdapter.cpp. No placement or draw behaviour lives here; module Off
// (MC2_VEGETATION_MODULE=0) skips load() and flush() entirely, and the same gate
// is ANDed into GosVegetation::isEnabled() so the VFX pass, the pipeline setup
// and the terrain mottle all read Off too.

#include "GroundScatter.h"
#include "VegetationAdapter.h"
#include "Gates/gate.h"
#include "Gates/render_options.h"
#include "gos_vegetation.h"
#include "mc2fmt.h"
#include "../GameOS/gameos/diagnostic_trace.h"

#include <cstdint>

namespace GameAdapters {
namespace GroundScatter {

namespace {
bool g_loaded = false;

const char* levelName(Level l) { return l == Level::Off ? "off" : l == Level::Low ? "low" : "high"; }

// Same effective enable as GosVegetation::isEnabled(): the gate AND not Low/Potato.
bool moduleOn() { return moduleEffective(mc2::gate::get<"MC2_VEGETATION_MODULE">(), mc2::options::lowCost()); }
}

bool load(const ActiveConfig& active, const PlacementInputs& inputs)
{
    const bool modOn = moduleOn();
    if (g_loaded && !(modOn && (active.groundCover != Level::Off || active.rocks != Level::Off) && inputs.terrain)) {
        GameAdapters::Vegetation::missionUnloaded();   // a previous load must not outlive an off-path reload
        g_loaded = false;
    }
    const bool anyOn = active.groundCover != Level::Off || active.rocks != Level::Off;
    if (modOn && anyOn && inputs.terrain) {
        // The adapter predates const-correct inputs; it only reads through these pointers.
        GameAdapters::Vegetation::missionLoaded(const_cast<Terrain*>(inputs.terrain), const_cast<MissionMap*>(inputs.gameMap));
        g_loaded = true;
    }
    // Diag-tag gated (MC2_DIAG_TAGS=VEG_MODULE), no new env gate; the box smoke asserts on it.
    if (mc2_diag::tagRequested("VEG_MODULE"))
        mc2::fmt::print_err("[VEG_MODULE v1] state={} cover={} rocks={} instances={:d}\n",
            modOn ? "on" : "off", levelName(active.groundCover), levelName(active.rocks),
            mc2::fmt::as_u32(modOn ? GosVegetation::instanceCount() : 0u));
    return true;
}

bool loadMission(Terrain* land, MissionMap* gameMap)
{
    const ActiveConfig active = deriveActive(moduleOn(),
        mc2::gate::get<"MC2_VEGETATION_CARDS">(), GosVegetation::groundCoverName());
    PlacementInputs in;
    in.terrain = land;
    in.gameMap = gameMap;
    return load(active, in);
}

void flush(const ViewParams& view, const float* terrainLightDir_4f, float timeSeconds,
           float camChunkX, float camChunkY, float camChunkZ)
{
    (void)view;   // per-view parameters are VEGETATION-06 T6, not 06.2
    if (!g_loaded) return;   // unloaded or module off (g_loaded is only set by an enabled load)
    GameAdapters::Vegetation::flush(terrainLightDir_4f, timeSeconds, camChunkX, camChunkY, camChunkZ);
}

void unload()
{
    // Always forwarded (the adapter's call was unconditional before 06.2).
    GameAdapters::Vegetation::missionUnloaded();
    g_loaded = false;
}

Diagnostics diagnostics()
{
    Diagnostics d;
    if (!g_loaded) return d;
    d.coverInstances = GosVegetation::instanceCount();   // rocks are counted inside the one population; hashes stay 0 (= none)
    return d;
}

} // namespace GroundScatter
} // namespace GameAdapters
