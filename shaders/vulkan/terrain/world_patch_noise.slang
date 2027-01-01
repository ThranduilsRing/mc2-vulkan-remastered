#include "glsl_compat.slang"
// world_patch_noise.slang -- the shared world-space ground patch field (owner ref 3: a green/olive sward
// mottled with dry straw patches at about 5-30 m). Self-contained (no other include), so the terrain
// fragment shader and the vegetation shaders colour ground and blades from the SAME field.
//
//   float2 worldPatchField(float2 worldXY)
//       worldXY = MC2 world X/Y in world units (terrain v_worldPos.xy; 4 wu ~= 1 m).
//       .x = dryness 0..1 (0 = green sward, 1 = dry straw patch), contrast-shaped value-noise fbm, 3 octaves at
//            WPN_BASE_WU, /2, /4 (120, 60, 30 wu = about 30, 15, 7.5 m features), plus a fine in-patch speckle
//            (WPN_SPECK_WU, about 5-10 m) that puts dry spots inside the green and green flecks inside the straw.
//       .y = hue jitter 0..1 inside the green sward (olive vs yellow-green), one octave at WPN_BASE_WU * 0.55.
//   float3 worldPatchColor(float2 field, float extraDry)
//       palette colour (colormap/albedo space) for that field; extraDry 0..1 pushes toward straw (coast, beaches).
//
// ONE field and ONE palette for ground and grass (sward-ground-unify): terrain_tier1.frag colours the ground and
// vfx_vegetation.frag colours the blades from these two functions, so a dry patch on the ground is a dry patch in
// the grass above it. The palette targets owner ref 3: muted olive-tan with straw/dirt patches, less saturated
// and less green than either the grass-ref3 or the ground-mottle-ref3 tip.
//
// Pure functions of world position: no time term (never temporal), stable under camera motion.
#ifndef WORLD_PATCH_NOISE_GLSL
#define WORLD_PATCH_NOISE_GLSL

static const float WPN_BASE_WU = 120.0;                         // largest patch wavelength, world units
static const float WPN_SPECK_WU = 22.0;                         // fine in-patch speckle wavelength (~5-10 m features)
static const float3  WPN_OLIVE        = float3(0.250, 0.255, 0.150);   // dusky olive sward
static const float3  WPN_YELLOW_GREEN = float3(0.315, 0.300, 0.180);   // olive-tan sward
static const float3  WPN_STRAW        = float3(0.470, 0.420, 0.300);   // dry straw / dirt patch

float wpn_hash(float2 p) {
    // Integer-lattice hash, sin-free (stable across drivers at large world coordinates).
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float wpn_value(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = wpn_hash(i);
    float b = wpn_hash(i + float2(1.0, 0.0));
    float c = wpn_hash(i + float2(0.0, 1.0));
    float d = wpn_hash(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// Pixel footprint in world units per pixel (fragment stage only; call outside non-uniform control flow).
float wpnFootprint(float2 worldXY) {
    return max(length(ddx(worldXY)), length(ddy(worldXY)));
}

// Sub-pixel fade for a feature of the given wavelength (wu): 1 while resolved, 0 once under ~1.4 px
// (the terrain detail-normal rule, f576144d9: clamp(2 - 2.83 * footprint * tiling, 0, 1)).
float wpnFade(float footprint, float wavelengthWU) {
    return clamp(2.0 - 2.83 * footprint / wavelengthWU, 0.0, 1.0);
}

// footprintWU: world units per pixel (wpnFootprint of the same position); the fine speckle fades out toward the
// field's own mean (no speckle) as it goes sub-pixel, so far views show the big patches, not pixel noise.
float2 worldPatchField(float2 worldXY, float footprintWU) {
    float2 p = worldXY / WPN_BASE_WU;
    // Rotate each octave so the value-noise lattice never lines up with the terrain grid.
    const float2x2 R = glsl_mat2(0.80, 0.60, -0.60, 0.80);
    float n = 0.45 * wpn_value(p);
    p = mul(R, p) * 2.03 + float2(17.1, 3.7);
    n += 0.32 * wpn_value(p);
    p = mul(R, p) * 2.01 + float2(-5.3, 11.9);
    n += 0.23 * wpn_value(p);
    // Contrast shape: connected straw patches and connected green; the finer octaves rag the edges.
    float dry = smoothstep(0.48, 0.57, n);
    // Fine in-patch speckle: dry spots in the green, a few green flecks in the straw (ref 3 grain at gameplay scale).
    // 512x512 spatial samples over 128x128 value-noise cells: threshold means
    // 0.20043 (dry) and 0.20630 (green). Keep their asymmetric contribution.
    float speckFade = wpnFade(footprintWU, WPN_SPECK_WU);
#if defined(TERRAIN_COMPATIBILITY) || defined(MC2_TERRAIN_FRAME_VK_SET3_SLANG)
    float speckMean = 0.120258 * (1.0 - dry) - 0.35 * 0.20630 * dry; // folded before rounding in GLSL
#else
    float speckMean = 0.60 * 0.20043 * (1.0 - dry) - 0.35 * 0.20630 * dry;
#endif
    float speckTerm = speckMean;
    if (speckFade > 0.0) {
        float speck = wpn_value(mul(glsl_mat2(0.60, -0.80, 0.80, 0.60), worldXY) / WPN_SPECK_WU + float2(-7.7, 29.3));
        speckTerm = 0.60 * smoothstep(0.60, 0.80, speck) * (1.0 - dry)
                  - 0.35 * (1.0 - smoothstep(0.20, 0.40, speck)) * dry;
    }
    dry = clamp(dry + lerp(speckMean, speckTerm, speckFade), 0.0, 1.0);
    float hue = wpn_value(mul(R, worldXY) / (WPN_BASE_WU * 0.55) + float2(41.0, -23.0));
    return float2(dry, hue);
}

float3 worldPatchColor(float2 field, float extraDry) {
    float3 sward = lerp(WPN_OLIVE, WPN_YELLOW_GREEN, field.y);
    float dry = clamp(field.x + extraDry * (1.0 - field.x), 0.0, 1.0);
    return lerp(sward, WPN_STRAW, dry);
}

#endif
