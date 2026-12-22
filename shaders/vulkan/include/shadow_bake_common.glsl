// shadow_bake_common.glsl -- CPU-only remainder (SLANG-CONVERT batch 05). The GPU resources and
// helpers moved to shadow_bake_common.slang (shadow_bake_pcss / _terrain_march / _resolve.comp.slang);
// this file keeps the two pure march helpers for tests/unit/test_shadow_bake_math.cpp, which includes
// it directly. Keep the bodies LOCKSTEP with the Slang twins in shadow_bake_common.slang.
//
// One descriptor set for all three passes: each pass reads the tile parameters and writes its own
// scratch image; the C++ side is vulkan_shadow_bake.cpp (BakeTileParams, LOCKSTEP std140). A "region"
// is one tile of the mask plus its apron, in mask texels; row 0 is its north edge.
#ifndef SHADOW_BAKE_COMMON_GLSL
#define SHADOW_BAKE_COMMON_GLSL

#include <algorithm>
namespace mc2shadow {
using std::clamp;
#define SHADOW_BAKE_INLINE inline

// Shared with the CPU doctest: the march's biased ray and cone clearance.
SHADOW_BAKE_INLINE float bakeTerrainRayHeight(float receiver, float distance, float tanAltitude) {
    return receiver + distance * tanAltitude + 0.5f;
}
SHADOW_BAKE_INLINE float bakeTerrainMarchVisibility(float rayHeight, float terrainHeight, float distance, float cone) {
    return clamp(0.5f + 0.5f * (rayHeight - terrainHeight) / (distance * cone), 0.0f, 1.0f);
}
#undef SHADOW_BAKE_INLINE

} // namespace mc2shadow
#endif
