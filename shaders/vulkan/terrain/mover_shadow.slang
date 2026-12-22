#include "glsl_compat.slang"
#ifndef MC2_MOVER_SHADOW_GLSL
#define MC2_MOVER_SHADOW_GLSL
// Fixed receiver seam. The producer may replace the union map with an atlas
// without changing terrain, water, object, overlay or vegetation callers.
[[vk::binding(24, 0)]] Sampler2D<float4> moverShadowMap;
struct MoverShadowFrame {
#if defined(TERRAIN_OVERLAY_RECEIVER) || defined(TERRAIN_COMPATIBILITY)
    row_major float4x4 matrix; // SPIR-V ColMajor, same bytes as the GLSL receiver.
#else
    float4x4 matrix;
#endif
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
#ifdef TERRAIN_COMPATIBILITY
    float4 taps = step(float4(depth), moverShadowMap.Gather(uv));
#else
    float4 taps = step(float4(depth), terrainGatherRed(moverShadowMap, uv));
#endif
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
#ifdef TERRAIN_OVERLAY_RECEIVER
    float4 light = mul(transpose(moverFrame.matrix), float4(samplePos, 1.0));
#elif defined(TERRAIN_COMPATIBILITY)
    float4 light = mul(float4(samplePos, 1.0), moverFrame.matrix);
#else
    float4 light = mul(moverFrame.matrix, float4(samplePos, 1.0));
#endif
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
    // Contact hardening without the bake's short-blocker lift: the penumbra is
    // meanD * tanT, so mech-height casters stay crisp away from the feet.
    // Raw depth shares the existing image view and descriptor slot.
    float tanT = moverFrame.sun.w;
    float worldToUV = moverFrame.params.w / moverFrame.params.x;
    // Movers need a dense local blocker search. Spacing the taps for a 480-wu
    // building missed short mech penumbras and returned lit before PCF ran.
    // 128 * tan(0.75 deg) keeps the 1.68-wu spacing of the old 64 * tan(1.5 deg).
    float search = max(128.0 * tanT, 1.5 * moverFrame.params.x);
    float sumD = 0.0, found = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float2 offset = float2(x, y) * search;
#ifdef TERRAIN_COMPATIBILITY
            float4 depths = moverShadowMap.Gather(pc.xy + offset * worldToUV);
#else
            float4 depths = terrainGatherRed(moverShadowMap, pc.xy + offset * worldToUV);
#endif
            // Mask the gathered vector instead of looping over dynamic components.
            // Keep the scalar accumulation order so blocker depth and count agree.
            float4 d = (float4(pc.z) - depths) / moverFrame.params.y;
            bool4 near = ((depths) < (float4(pc.z - bias)));
            bool4 reach = ((d * tanT) >= (float4(length(offset) - moverFrame.params.x)));
            bool4 accept = bool4(near.x && reach.x, near.y && reach.y, near.z && reach.z, near.w && reach.w);
#if defined(TERRAIN_OVERLAY_RECEIVER) || defined(TERRAIN_COMPATIBILITY)
            // GLSL mix with a bvec4 mask selects components without arithmetic.
            float4 ds = select(accept, d, float4(0.0));
            float4 ns = select(accept, float4(1.0), float4(0.0));
#else
            float4 ds = lerp(float4(0.0), d, accept);
            float4 ns = lerp(float4(0.0), float4(1.0), accept);
#endif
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
    // A continuous world-space phase avoids square filter-rotation cells on
    // magnified shadows. The penumbra always covers more than one depth texel.
    float rotation = dot(worldPos.xy, float2(0.067, 0.113)) / max(moverFrame.params.x, 1.0);
    float visibility = 0.0;
    // Rotate the same Vogel direction by its constant step; evaluate the
    // pixel's sine/cosine once instead of once for every filter sample.
    float2 direction = float2(cos(rotation), sin(rotation));
#if defined(TERRAIN_OVERLAY_RECEIVER) || defined(TERRAIN_COMPATIBILITY)
    const float2 turn = float2(-0.737368882, 0.67549032); // glslang-folded cos/sin of 2.39996323
#else
    const float2 turn = float2(cos(2.39996323), sin(2.39996323));
#endif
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
#endif
