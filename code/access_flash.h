// code/access_flash.h -- ACCESS-07 "Reduce flashes": the one brightness scale every flash source reads.
//
// WHAT: flashScale() for the dynamic explosion lights (code/carnage.cpp) and dimFlashes() for the additive particle groups (explosions,
// muzzle flashes, impact glows) the VFX bridge draws (GameOS/gameos/gos_particle_bridge.cpp). WHY: photosensitive players need the bright,
// fast flashes of a battle dimmed without losing the effects themselves. Off (the default) is exactly 1: no copy, no multiply, the shipped look.
// Presentation only: nothing here is read by the simulation, saved or sent over the wire. Header-only, standard library only, so the unit
// test sees the same code the game runs.
// NOT COVERED (origin/main 0c8efb48e1): there is no camera shake in this game (grep shake|jitter|bob over code/mclib: no camera hit); weather
// lightning sets TerrainQuad::lighteningLevel, but the Vulkan terrain snapshot field it feeds (gos_terrain_lighting.cpp sn.lightening) has
// no reader, so lightning does not flash today. A lane that adds either must read reduceFlashes.
#pragma once

namespace mc2::access {

// Reduced flashes keep about a third of their brightness: still readable as an explosion, no longer a white-out.
inline constexpr float kReducedFlash = 0.35f;

inline float flashScale(bool reduce) { return reduce ? kReducedFlash : 1.0f; }

// mclib/particles/batcher.h GroupInfo::blendMode: 0 alpha (smoke, dust: kept), 1 SRC_ALPHA/ONE and 2 ONE/ONE (additive flashes).
inline bool isFlashBlend(int blendMode) { return blendMode == 1 || blendMode == 2; }

// Multiplies the RGB of every record in an additive group by scale (alpha groups and alpha are untouched). Group ranges are clipped to
// [0, count). Returns how many records were dimmed.
template <class Particle, class Group>
unsigned dimFlashes(Particle* records, unsigned count, const Group* groups, unsigned numGroups, float scale) {
    if (!records || !groups) return 0;
    unsigned dimmed = 0;
    for (unsigned g = 0; g < numGroups; ++g) {
        if (!isFlashBlend(groups[g].blendMode)) continue;
        const unsigned begin = groups[g].start < count ? groups[g].start : count;
        const unsigned end = groups[g].count < count - begin ? begin + groups[g].count : count;
        for (unsigned i = begin; i < end; ++i) {
            records[i].color[0] *= scale;
            records[i].color[1] *= scale;
            records[i].color[2] *= scale;
            ++dimmed;
        }
    }
    return dimmed;
}

}  // namespace mc2::access
