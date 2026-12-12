// Set 1 terrain and environment for volumetric fog, water and object receivers.
// Mover resources remain in set 0. Object receivers omit the binding 17 ground mask.
#ifndef MC2_TERRAIN_FRAME_VK_SET1_SLANG
#define MC2_TERRAIN_FRAME_VK_SET1_SLANG
#include "../terrain/glsl_compat.slang"
#include "../terrain/lighting.slang"

#include "terrain_frame_ubo_vk_set1.slang"
// Mech includes the environment at set 0 before selecting terrain set 1.
#ifndef GPU_ABI_ENVIRONMENTUBO_GEN_SLANG
#include "environment_ubo_vk_set1.slang"   // uEnv: the per-frame mission environment block (binding 26, set 1)
#endif

#ifdef TERRAIN_COMPATIBILITY
#include "../terrain/mover_shadow.slang"
#else
#include "mover_shadow.slang"
#endif

#endif
[[vk::binding(2, 1)]] Sampler2D<float4> u_colormap;
// CEMENT/ROAD: the VK-owned copy-once import of the GL cement atlas (REPEAT sampler) +
// the map-load snapshot of the GL per-vertex cement-word SSBO (GL binding 25).
[[vk::binding(3, 1)]] Sampler2DArray<float4> u_cementArt;
[[vk::binding(4, 1)]] StructuredBuffer<uint> uC_cementWordsF;

// VK-PARITY-TERRAIN-2: the GL terrain light pool (GL binding 28) + world-XY light grid
// (GL bindings 29/30). Per-parity host-visible copies of the SAME CPU arrays the GL
// producer (gos_terrain_lighting.cpp PackAndDispatch / BuildAndUploadLightGrid) uploads
// each frame.
struct PoolLight {
    float3  position;        // MC2 world (same frame as v_worldPos)
    uint  lightType;       // 1=point 2=spot 3=terrain, 0=skip
    float3  color;           // R/G/B normalized 0..1
    float closeDistance;
    float farDistance;
    float oneOverDistance;
    float _plPad1;         // >0.5 = mover-attached (producer flag)
    float intensity;
};
[[vk::binding(11, 1)]] StructuredBuffer<PoolLight> poolLights;
[[vk::binding(12, 1)]] StructuredBuffer<uint2> lightGridCells;
[[vk::binding(13, 1)]] StructuredBuffer<uint> lightGridIndices;
// LOCAL-LIGHTS-2: local-light shadow atlas (shadow island; D16 depth, plain sampler + gather).
[[vk::binding(19, 1)]] Sampler2D<float4> u_localShadowAtlas;
#define MC2_LOCAL_SHADOW_ATLAS 1
#define TLP_CEMENT_WORD(i) uC_cementWordsF[i]
#define TLP_POOL_BUDGET uT._lightPad0   // per-cell pool light cap, 0 = unlimited
#include "../terrain/terrain_light_pool.slang"
// Night ground uses a prelit receiver scale; the weather-dimmed camera ambient
// makes unbaked cement much darker than the neighbouring burnin. Share the ground
// receiver response at night, retaining the existing flat light exactly by day.
float3 cementReceiverLight() {
    float3 flatLight = float3(uT.missionFlatR, uT.missionFlatG, uT.missionFlatB);
    return lerp(flatLight, 0.6 * sqrt(max(flatLight * uEnv.sceneLight.x * uEnv.sceneLight.yzw,
                                  float3(0.0))), moverFrame.light.x);
}
// The includers define TERRAIN_OBJECT_RECEIVER, so ground_shadow.slang (binding 17)
// is not included -- the #ifndef TERRAIN_OBJECT_RECEIVER branch of terrain_frame_vk.glsl.
#endif
