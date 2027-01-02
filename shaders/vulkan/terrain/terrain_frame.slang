#include "glsl_compat.slang"
// Set 0 is shared by the baked terrain, overlay and decal passes. The latter
// two mirror GLSL matrix storage and have no baked-quality specializations.
#ifndef TERRAIN_FRAME_VK_GLSL
#define TERRAIN_FRAME_VK_GLSL
#include "lighting.slang"

[[vk::constant_id(49)]] const int kGroundMask = -1;
#define TS_groundLook (uT.groundRockLook & kGroundMask)
#define TS_forestFloor ((TS_groundLook & 32768) != 0)
#define TS_groundLight ((TS_groundLook & 65536) != 0)
#define TS_baseGround ((TS_groundLook & 524288) != 0)
#define TS_worn ((kGroundMask & 8192) != 0 && (uT.concreteDetail & 64) != 0)
#define TS_wornTable ((kGroundMask & 16777216) != 0 && TS_worn)   // a table of broken paving lies over the mission; else its whole code is left out
#if defined(TERRAIN_OVERLAY_RECEIVER) || defined(TERRAIN_COMPATIBILITY)
#include "../include/terrain_frame_ubo_vk_set0.slang"
#else
#include "../include/terrain_frame_ubo_vk.slang"
#endif
#include "../include/environment_ubo_vk.slang"   // uEnv: the per-frame mission environment block (binding 26)
#include "mover_shadow.slang"

[[vk::binding(2, 0)]] Sampler2D<float4> u_colormap;
// CEMENT/ROAD: the VK-owned copy-once import of the GL cement atlas (REPEAT sampler) +
// the map-load snapshot of the GL per-vertex cement-word SSBO (GL binding 25).
[[vk::binding(3, 0)]] Sampler2DArray<float4> u_cementArt;
[[vk::binding(4, 0)]] StructuredBuffer<uint> uC_cementWordsF;
[[vk::binding(33, 0)]] StructuredBuffer<uint> uH_hardRecords;   // hard-ground field records (hard_field.slang)
[[vk::binding(34, 0)]] Sampler2D<float4> u_hardAtlas;           // its distance atlas

// VK-PARITY-TERRAIN-2: the GL terrain light pool (GL binding 28) + world-XY light grid
// (GL bindings 29/30). Per-parity host-visible copies of the SAME CPU arrays the GL
// producer (gos_terrain_lighting.cpp PackAndDispatch / BuildAndUploadLightGrid) uploads
// each frame. Member names match the GL frag so the shared include body compiles as-is.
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
[[vk::binding(11, 0)]] StructuredBuffer<PoolLight> poolLights;
[[vk::binding(12, 0)]] StructuredBuffer<uint2> lightGridCells;
[[vk::binding(13, 0)]] StructuredBuffer<uint> lightGridIndices;
// LOCAL-LIGHTS-2: local-light shadow atlas (shadow island; D16 depth, plain sampler + gather).
[[vk::binding(19, 0)]] Sampler2D<float4> u_localShadowAtlas;
#define MC2_LOCAL_SHADOW_ATLAS 1
#define TLP_CEMENT_WORD(i) uC_cementWordsF[i]
#ifdef TERRAIN_COMPATIBILITY
#define TS_aoMatOn (uT.groundAoMaterial > 0.0)
#elif !defined(TERRAIN_OVERLAY_RECEIVER)
// Quality states that are fixed for a mission (TerrainSpecKey::quality): specialised so a lean pipeline carries none of the dead branches (VGPR/ICache);
// -1 keeps the uniform path for generic pipelines.
[[vk::constant_id(32)]] const int kSp_bakedDetail = -1;
#define TS_bakedDetail (kSp_bakedDetail < 0 ? uT.bakedDetail : kSp_bakedDetail)
[[vk::constant_id(33)]] const int kSp_aoShape = -1;
#define TS_aoShapeOn (kSp_aoShape < 0 ? (uT.groundAoShape > 0.0) : (kSp_aoShape != 0))
[[vk::constant_id(34)]] const int kSp_aoMat = -1;
#define TS_aoMatOn (kSp_aoMat < 0 ? (uT.groundAoMaterial > 0.0) : (kSp_aoMat != 0))
#endif
#define TLP_POOL_BUDGET uT._lightPad0   // per-cell pool light cap, 0 = unlimited
#include "terrain_light_pool.slang"
// Night ground uses a prelit receiver scale; the weather-dimmed camera ambient
// makes unbaked cement much darker than the neighbouring burnin. Share the ground
// receiver response at night, retaining the existing flat light exactly by day.
float3 cementReceiverLight() {
    float3 flatLight = float3(uT.missionFlatR, uT.missionFlatG, uT.missionFlatB);
    return lerp(flatLight, 0.6 * sqrt(max(flatLight * uEnv.sceneLight.x * uEnv.sceneLight.yzw,
                                  float3(0.0))), moverFrame.light.x);
}
#ifndef TERRAIN_OBJECT_RECEIVER
#include "ground_shadow.slang"
#endif
#endif
