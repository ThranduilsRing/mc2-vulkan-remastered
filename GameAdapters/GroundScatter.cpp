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
#include "gos_vegetation.h"
#include "mc2fmt.h"
#include "../GameOS/gameos/diagnostic_trace.h"

#include <cstdint>

extern void gos_terrain_indirect_PrepareHardField();

namespace GameAdapters {
namespace GroundScatter {

namespace {
bool g_loaded = false;

const char* levelName(Level l) { return l == Level::Off ? "off" : l == Level::Low ? "low" : "high"; }
}

bool load(const ActiveConfig& active, const PlacementInputs& inputs)
{
    const bool moduleOn = mc2::gate::get<"MC2_VEGETATION_MODULE">();
    const bool anyOn = active.groundCover != Level::Off || active.rocks != Level::Off;
    if (moduleOn && anyOn && inputs.terrain) {
        // The adapter predates const-correct inputs; it only reads through these pointers.
        GameAdapters::Vegetation::missionLoaded(const_cast<Terrain*>(inputs.terrain), const_cast<MissionMap*>(inputs.gameMap));
        g_loaded = true;
    }
    // Diag-tag gated (MC2_DIAG_TAGS=VEG_MODULE), no new env gate; the box smoke asserts on it.
    if (mc2_diag::tagRequested("VEG_MODULE"))
        mc2::fmt::print_err("[VEG_MODULE v1] state={} cover={} rocks={} instances={:d}\n",
            moduleOn ? "on" : "off", levelName(active.groundCover), levelName(active.rocks),
            mc2::fmt::as_u32(moduleOn ? GosVegetation::instanceCount() : 0u));
    return true;
}

bool loadMission(Terrain* land, MissionMap* gameMap)
{
    // Every load path (new mission, save load, editor) ends here; the hard-ground field needs the terrain only, whatever the plant options say.
    gos_terrain_indirect_PrepareHardField();
    GosVegetation::latchGroundPebbles();
    const ActiveConfig active = deriveActive(mc2::gate::get<"MC2_VEGETATION_MODULE">(),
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
    if (!mc2::gate::get<"MC2_VEGETATION_MODULE">()) return;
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
