// terrain_frame_vk_set1.slang -- set-1 twin of terrain_frame_vk.glsl for the Slang
// volumetric_fog passes (TERRAIN_RESOURCE_SET 1), SLANG-CONVERT batch 06. Every terrain
// resource carries the explicit set-1 binding the GLSL selects with TERRAIN_RESOURCE_SET;
// the mover-shadow seam stays set 0 exactly as mover_shadow.glsl declares it (bindings
// 24/25, not TERRAIN_RESOURCE_SET). Differences from the set-0 terrain/terrain_frame.slang
// twin, each matching terrain_frame_vk.glsl: no specialization constants 32..34 (the GLSL
// declares none) and the MoverShadowFrame matrix carries `row_major` (SPIR-V ColMajor like
// the GLSL block; the set-0 slang twin's plain float4x4 is RowMajor for the baked upload,
// and no volumetric path reaches the matrix -- only moverFrame.light in the retention
// identity and cementReceiverLight). The includers define TERRAIN_OBJECT_RECEIVER, so
// ground_shadow (binding 17) is not part of either module, as in GLSL.
#ifndef MC2_TERRAIN_FRAME_VK_SET1_SLANG
#define MC2_TERRAIN_FRAME_VK_SET1_SLANG
#include "../terrain/glsl_compat.slang"
#include "../terrain/lighting.slang"

#include "terrain_frame_ubo_vk_set1.slang"
#include "environment_ubo_vk_set1.slang"   // uEnv: the per-frame mission environment block (binding 26, set 1)

[[vk::binding(24, 0)]] Sampler2D<float4> moverShadowMap;
struct MoverShadowFrame {
    row_major float4x4 matrix;
    float4 params; // world texel, reciprocal depth span, normal offset, reciprocal map side
    float4 sun;
    float4 mask; // west, north, reciprocal world span, ready
    int4 flags; // active, coverage enabled, quality, reserved
    float4 light; // x: night fade; y: spatial filter sample count; z: mover night fade
    uint4 coverage[900]; // 120x120 cells, nearest caster depth UNORM8 per byte, 255 = empty
};
[[vk::binding(25, 0)]] ConstantBuffer<MoverShadowFrame> moverFrame;

// Floor of a directional sun shadow for this mission's light: the day floor by day, rising toward 1
// (no shadow) as the night profile takes the sun away. Every sun-shadow receiver uses it.
float sunShadowFloor(float dayFloor) { return lerp(dayFloor, 1.0, moverFrame.light.x); }
// Same for a mover (mech/prop) shadow: faded by the moon's share of the light, so a mech keeps a readable shadow at night.
float moverShadowFloor(float dayFloor) { return lerp(dayFloor, 1.0, moverFrame.light.z); }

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
