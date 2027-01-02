// terrain_frame_vk_set3.slang -- set-3 port of the former GLSL terrain_frame_vk for the Slang
// vfx_vegetation / vfx_particle fragment passes (TERRAIN_RESOURCE_SET 3), SLANG-CONVERT batch 07.
// Every terrain resource carries the explicit set-3 binding the GLSL selects with
// TERRAIN_RESOURCE_SET; the mover-shadow seam stays set 0 exactly as terrain/mover_shadow.slang declares
// it (bindings 24/25), with the full moverVisibilityEx port (needed here, unlike the set-1 twin's
// retention-only seam). The MoverShadowFrame matrix carries `row_major` (SPIR-V ColMajor like
// the GLSL block; the set-0 terrain/mover_shadow.slang twin's plain float4x4 is RowMajor for the
// baked upload and was not reused), so GLSL `matrix * v` becomes mul(transpose(matrix), v).
// No specialization constants 32..34 (the GLSL declares none). ground_shadow (binding 17, set 0)
// IS included: neither includer defines TERRAIN_OBJECT_RECEIVER, as in GLSL.
#ifndef MC2_TERRAIN_FRAME_VK_SET3_SLANG
#define MC2_TERRAIN_FRAME_VK_SET3_SLANG
#include "../terrain/glsl_compat.slang"
#include "../terrain/lighting.slang"

#include "terrain_frame_ubo_vk_set3.slang"
#include "environment_ubo_vk_set3.slang"   // uEnv: the per-frame mission environment block (binding 26, set 3)

// Fixed receiver seam. The producer may replace the union map with an atlas
// without changing terrain, water, object, overlay or vegetation callers.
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

float moverCompare(float2 uv, float depth) {
    float4 taps = step(float4(depth), moverShadowMap.GatherRed(uv));
    float2 f = frac(uv / moverFrame.params.w - 0.5);
    return lerp(lerp(taps.w, taps.z, f.x), lerp(taps.x, taps.y, f.x), f.y);
}

// slopeBias > 0: a static-prop receiver. The building is its own caster in this map, so a wall near the terminator
// (N.L small) needs its normal offset and depth bias to grow with the surface slope, or its texels stair-step against
// themselves (ATC acne). Ground and mover receivers pass 0, so contact shadows keep the exact bias (no peter-panning).
float moverVisibilityEx(float3 worldPos, float3 N, float slopeBias) {
    if (moverFrame.flags.x == 0) return 1.0;
    float ndl = clamp(dot(N, moverFrame.sun.xyz), 0.0, 1.0);
    float slope = slopeBias != 0.0 ? slopeBias * min(sqrt(max(1.0 - ndl * ndl, 0.0)) / max(ndl, 0.2), 4.0) : 0.0;   // ground and mover receivers pass 0: skip the sqrt and divide (exact)
    float3 samplePos = worldPos + N * moverFrame.params.z * (1.0 + slope);
    float4 light = mul(transpose(moverFrame.matrix), float4(samplePos, 1.0));
    float3 pc = light.xyz / light.w;
    pc.xy = pc.xy * 0.5 + 0.5;
    if (any(pc != clamp(pc, 0.0, 1.0))) return 1.0;
    if (moverFrame.flags.y != 0) {
        uint2 tile = min(uint2(pc.xy * 120.0), uint2(119));
        uint cell = tile.y * 120u + tile.x;
        uint lo = (moverFrame.coverage[cell >> 4u][(cell >> 2u) & 3u] >> ((cell & 3u) * 8u)) & 255u;
        if (lo == 255u || pc.z * 255.0 < float(lo)) return 1.0;
    }
    float bias = 2.0 / 65535.0 + (0.25 + 0.75 * slope) * moverFrame.params.x * moverFrame.params.y;
    float tanT = moverFrame.sun.w;
    float worldToUV = moverFrame.params.w / moverFrame.params.x;
    float search = max(128.0 * tanT, 1.5 * moverFrame.params.x);
    float sumD = 0.0, found = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float2 offset = float2(x, y) * search;
            float4 depths = moverShadowMap.GatherRed(pc.xy + offset * worldToUV);
            // Mask the gathered vector instead of looping over dynamic components.
            // Keep the scalar accumulation order so blocker depth and count agree.
            float4 d = (float4(pc.z) - depths) / moverFrame.params.y;
            bool4 near = ((depths) < (float4(pc.z - bias)));
            bool4 reach = ((d * tanT) >= (float4(length(offset) - moverFrame.params.x)));
            bool4 accept = bool4(near.x && reach.x, near.y && reach.y, near.z && reach.z, near.w && reach.w);
            float4 ds = lerp(float4(0.0), d, accept);
            float4 ns = lerp(float4(0.0), float4(1.0), accept);
            sumD += ds.x; sumD += ds.y; sumD += ds.z; sumD += ds.w;
            found += ns.x; found += ns.y; found += ns.z; found += ns.w;
        }
    }
    if (found == 0.0) return 1.0;
    float meanD = sumD / found;
    // Floor of the filter radius shrinks with the sharpness knob (light.w 0..3): old 1.5 texel / 1 wu down to 0.5 texel / 0 wu.
    float sharp = clamp(moverFrame.light.w / 3.0, 0.0, 1.0);
    float radius = max(meanD * tanT, max(lerp(1.5, 0.5, sharp) * moverFrame.params.x, lerp(1.0, 0.0, sharp)));
    int count = min(moverFrame.flags.z == 0 ? 12 : 32, int(moverFrame.light.y));
    // World-anchored rotation breaks up repeated edge bands without a temporal
    // sequence or a camera-dependent pattern.
    float rotation = dot(worldPos.xy, float2(0.067, 0.113)) / max(moverFrame.params.x, 1.0);
    float visibility = 0.0;
    // Rotate the same Vogel direction by its constant step; evaluate the
    // pixel's sine/cosine once instead of once for every filter sample.
    float2 direction = float2(cos(rotation), sin(rotation));
    const float2 turn = float2(-0.737368882, 0.67549032); // glslang-folded cos/sin of 2.39996323
    for (int i = 0; i < count; ++i) {
        float r = sqrt((float(i) + 0.5) / float(count)) * radius;
        visibility += moverCompare(pc.xy + r * direction * worldToUV, pc.z - bias);
        direction = float2(direction.x * turn.x - direction.y * turn.y,
                           direction.x * turn.y + direction.y * turn.x);
    }
    // No distance fade: a mover's shadow keeps its darkness from the feet to the tip.
    return visibility / float(count);
}
float moverVisibility(float3 worldPos, float3 N) { return moverVisibilityEx(worldPos, N, 0.0); }

[[vk::binding(2, 3)]] Sampler2D<float4> u_colormap;
// CEMENT/ROAD: the VK-owned copy-once import of the GL cement atlas (REPEAT sampler) +
// the map-load snapshot of the GL per-vertex cement-word SSBO (GL binding 25).
[[vk::binding(3, 3)]] Sampler2DArray<float4> u_cementArt;
[[vk::binding(4, 3)]] StructuredBuffer<uint> uC_cementWordsF;
[[vk::binding(33, 3)]] StructuredBuffer<uint> uH_hardRecords;   // hard-ground field records (hard_field.slang)
[[vk::binding(34, 3)]] Sampler2D<float4> u_hardAtlas;           // its distance atlas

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
[[vk::binding(11, 3)]] StructuredBuffer<PoolLight> poolLights;
[[vk::binding(12, 3)]] StructuredBuffer<uint2> lightGridCells;
[[vk::binding(13, 3)]] StructuredBuffer<uint> lightGridIndices;
// LOCAL-LIGHTS-2: local-light shadow atlas (shadow island; D16 depth, plain sampler + gather).
[[vk::binding(19, 3)]] Sampler2D<float4> u_localShadowAtlas;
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
// Neither includer defines TERRAIN_OBJECT_RECEIVER, so ground_shadow (binding 17,
// set 0) is included -- the #ifndef TERRAIN_OBJECT_RECEIVER branch of terrain_frame_vk_set3.slang.
#include "../terrain/ground_shadow.slang"
#endif
