#include "glsl_compat.slang"
// Hex-tiling anti-repetition, after Morten S. Mikkelsen, "Practical Real-Time Hex-Tiling", JCGT 2022 (reference code MIT licence,
// Copyright (c) 2022 Morten S. Mikkelsen; https://github.com/mmikk/hextile-demo). Ported to GLSL: triangle-grid cell weights, per-vertex
// rotation + random offset, variance-preserving blend (the paper's contrast-preserving form, constant mean per channel).
// Sampled with textureGrad and the rotated original derivatives, so the footprint (mip) matches the untiled lookup. Normal maps: tangent
// xy (rg) is rotated back by each tap's rotation before blending.
// Per-vertex random offset from an exact integer hash (release hexHash fix: the old frac(sin(dot)) seamed across cell edges).
float2 hexHash(float2 p) {
    uint2 q = uint2(int2(p) + int2(65536));
    q = q * 1664525u + 1013904223u;
    q.x += q.y * 1664525u; q.y += q.x * 1664525u;
    q ^= q >> 16u;
    q.x += q.y * 1664525u; q.y += q.x * 1664525u;
    q ^= q >> 16u;
    return float2(q >> 8u) * (1.0 / 16777216.0);
}
static const float HEX_CELL = 1.7;   // hex cell width in texture repeats (paper: ~0.29): bigger cells keep more of each scan's own structure intact
static const float HEX_K = 3.4641016 / HEX_CELL;
float2 hexCen(float2 v) { return float2(v.x + 0.5 * v.y, v.y / 1.15470054) / HEX_K; }
float2x2 hexRot(float2 v, float strength) {
    float a = glsl_mod(abs(v.x * v.y) + abs(v.x + v.y) + 3.14159265, 6.2831853);
    a = (a > 3.14159265 ? a - 6.2831853 : a) * strength;
    return glsl_mat2(cos(a), sin(a), -sin(a), cos(a));
}
// TERRAIN-TAP-CULL (gate MC2_TERRAIN_TAP_CULL; 0 = every tap as before): terrain texture reads whose result cannot reach the pixel are skipped.
// Only reads that are provably unused are skipped (exact: no weight threshold; hex cells are always sampled, the 1/512 cell cull was approximate).
[[vk::constant_id(36)]] const int kTerrainTapCull = 1;
// lowLod >= 0: the alpha (height) keeps only detail finer than that mip. A scan's low-frequency alpha differs between the random per-cell
// offsets, which painted a visible cell lattice onto flat ground wherever alpha scales the albedo (crNavigable); `mean.a` is the alpha
// level the high-passed result is centred on.
float4 hexTileGrad(Sampler2DArray<float4> tex, float layer, float2 uv, float2 dx, float2 dy, float rotStrength, bool isNormal, float4 mean, float lowLod) {
    float2 sk = uv * HEX_K; sk.y = -0.57735027 * sk.x + 1.15470054 * sk.y;
    float2 base = floor(sk);
    float3 t = float3(frac(sk), 0.0); t.z = 1.0 - t.x - t.y;
    float s = step(0.0, -t.z), s2 = 2.0 * s - 1.0;
    float3 w = float3(-t.z * s2, s - t.y * s2, s - t.x * s2);
    w = w * w * w; w /= (w.x + w.y + w.z);   // narrow blend seams: the linear blend averaged crisp ledges away (cliff bar); the cube keeps most of each cell pure
    float2 v[3] = float2[3](base + float2(s, s), base + float2(s, 1.0 - s), base + float2(1.0 - s, s));
    float4 acc = float4(0.0);
    // A footprint whose finer axis spans >= 2^(lowLod+1) texels samples a mip at least one above lowLod: the alpha high-pass (c.a - level lowLod) is then 1-2 LSB
    // of its centre, so the second read is skipped and the alpha stays at `mean.a`. R only rotates, so the lengths of dx / dy are R-independent.
    bool lowPass = lowLod >= 0.0;
    if (lowPass) {
        float2 texels = float2(texSize2D(tex));
        lowPass = log2(min(length(dx * texels), length(dy * texels))) < lowLod + 1.0;
    }
    for (int i = 0; i < 3; ++i) {
        float2 cen = hexCen(v[i]); float2x2 R = hexRot(v[i], rotStrength);
        float3 tuv = float3(mul(R, uv - cen) + cen + hexHash(v[i]), layer);
        float4 c = tex.SampleGrad(tuv, mul(R, dx), mul(R, dy));
        if (lowLod >= 0.0) {
            if (lowPass) c.a = clamp(c.a - tex.SampleLevel(tuv, lowLod).a + mean.a, 0.0, 1.0);
            else c.a = mean.a;
        }
        // Rotate in row-down UV space, then restore the authored NormalGL basis.
        if (isNormal) c.rg = (float2(1.0, -1.0) * mul(transpose(R), (c.rg * 2.0 - 1.0) * float2(1.0, -1.0))) * 0.5 + 0.5;
        acc += w[i] * c;
    }
    return clamp(mean + (acc - mean) / sqrt(dot(w, w)), 0.0, 1.0);
}
float4 hexTileGrad(Sampler2DArray<float4> tex, float layer, float2 uv, float2 dx, float2 dy, float rotStrength, bool isNormal, float4 mean) {
    return hexTileGrad(tex, layer, uv, dx, dy, rotStrength, isNormal, mean, -1.0);
}
static const float HEX_ROT_CLIFF = 0.0;   // offset-only on cliffs: rotating the scan turned its horizontal strata diagonal (proof 1, owner bar: cliff look unchanged)
