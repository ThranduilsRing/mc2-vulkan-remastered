// shadow_bake_stage.h -- PERF-03.4: the staging half of the local-light shadow bake, with no Vulkan types.
//
// WHAT: for each tile that bakes this frame, pick the static casters that can shadow it (a mech lamp's list is cached in
// contact[]), group them into per-type runs and append their instances to one staged upload.
// WHY a header: the staged/runs/scratch containers are retained by the recording owner across baking frames, so the helper
// owns the clears that make a reused container read as a fresh one (clear keeps capacity). The unit test drives this exact body.
#pragma once
#include "local_light_shadow.h"
#include <cmath>
#include <cstdint>
#include <vector>

namespace mc2localshadow {

// Mirrors the per-tile caster record the live island keeps for a night mech lamp (ContactBake): only the pick cache is read here.
struct BakeStageContact {
    bool picked = false;
    float pickPos[3] = {};
    uint32_t pickPacked = 0;
    float pickReach = 0.0f;
    std::vector<uint32_t> casters;
};

// `tiles`/`bake[bakeCount]`: the tiles to bake (ordinal bi -> tile bake[bi]). `contact` is indexed by tile id, `runs` by bake ordinal.
// Run is {typeID, firstInstance, count}; Leaf has typeID and modelMatrix (see pickTileCasters).
template <class Leaf, class Contact, class Run>
inline void stageBakeBatch(const std::vector<Leaf>& leaves, const Tile* tiles, const uint32_t* bake, uint32_t bakeCount,
                           Contact* contact, std::vector<Leaf>& staged, std::vector<Run>* runs, std::vector<uint32_t>& scratch) {
    staged.clear();
    scratch.clear();
    for (uint32_t i = 0; i < kTiles; ++i) runs[i].clear();
    const auto dist2 = [](const float a[3], const float b[3]) {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return dx * dx + dy * dy + dz * dz;
    };
    for (uint32_t bi = 0; bi < bakeCount; ++bi) {
        const Tile& T = tiles[bake[bi]];
        const std::vector<uint32_t>* picked = &scratch;
        if ((T.packedType & kContactBit) != 0) {
            auto& c = contact[bake[bi]];
            if (!c.picked || c.pickPacked != T.packedType || std::fabs(c.pickReach - T.farDistance) > 0.5f ||
                dist2(c.pickPos, T.pos) > kCasterCacheMove * kCasterCacheMove) {
                pickTileCasters(leaves, T, c.casters, kCasterCacheMove);
                c.picked = true;
                std::copy(T.pos, T.pos + 3, c.pickPos);
                c.pickPacked = T.packedType;
                c.pickReach = T.farDistance;
            }
            picked = &c.casters;
        } else {
            pickTileCasters(leaves, T, scratch);
        }
        const std::vector<uint32_t>& pick = *picked;
        for (size_t i = 0; i < pick.size();) {
            const uint32_t tid = leaves[pick[i]].typeID;
            size_t j = i;
            while (j < pick.size() && leaves[pick[j]].typeID == tid) ++j;
            runs[bi].push_back({tid, static_cast<uint32_t>(staged.size()), static_cast<uint32_t>(j - i)});
            for (size_t k = i; k < j; ++k) staged.push_back(leaves[pick[k]]);
            i = j;
        }
    }
}

} // namespace mc2localshadow
