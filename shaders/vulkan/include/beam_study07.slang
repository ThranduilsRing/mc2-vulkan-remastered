// beam_study07.slang -- the glsl-studies "sweeping searchlight" beam, shared by the night fog composite (Slang) and its C++
// test (tests/unit/test_beam_study07.cpp compiles this exact arithmetic).
// Adapted from https://github.com/gokayfem/glsl-studies volumes/lib/07_sweeping_searchlight.glsl and 00_common.glsl
// (lattice, grain, billow) @bda440a, MIT, (c) 2026 Gokay Aydogan.
// MODDING-11.1 toy prototype: read only when the froxel UBO says volume.shaft.z == 1 (the toy's --beam study07); the game
// never sets it, so stock beams keep the Gaussian shaft in volumetric_fog.frag.slang.
//
// Their scene -> ours: the study's cone thresholds are cosines of the angle to the aim (inner lobe 0.983 = 10.6 deg).
// Ours measure the angle in units of the lamp's drawn core (across = angle / coreAngle); the study's inner-lobe edge is
// mapped onto across = 1, so the outer lobe ends at across 1.80, inside the shaft clip (2 x core). Their inverse-square
// falloff 1 / (0.22 + r^2) runs over about 4 study units of beam; ours over the lamp's reach (range 0..1), so r = 4 * range,
// normalised to 1 at the lamp, with the stock reach fade kept so the beam ends at the light's sphere. Their medium
// (.31 + .32 * billow(3p + drift)) modulates our height-fog density around its mean (0.47), at 100 wu per study unit.
#ifndef MC2_BEAM_STUDY07_SLANG
#define MC2_BEAM_STUDY07_SLANG

#ifdef __cplusplus
#include <math.h>   // .h: the Slang dependency scan skips it (slang_compile.py)
#include <stdint.h>
#define BS7_INLINE inline
#define BS7_UINT uint32_t
#define BS7_COS(x) cosf(x)
#define BS7_FLOOR(x) floorf(x)
namespace mc2beam07 {
#else
#define BS7_INLINE
#define BS7_UINT uint
#define BS7_COS(x) cos(x)
#define BS7_FLOOR(x) floor(x)
#endif

// The study's cone: two lobes on the cosine of the angle to the aim.
#define BS7_OUTER_LO 0.945f
#define BS7_OUTER_HI 0.976f
#define BS7_INNER_LO 0.983f
#define BS7_INNER_HI 0.997f
#define BS7_OUTER_WEIGHT 0.24f
#define BS7_INNER_WEIGHT 0.76f
// acos(BS7_INNER_LO): the study angle that lands on one core width (radians).
#define BS7_CORE_RAD 0.18465311f
// Softened core of the inverse-square falloff, and the study units the lamp's reach spans.
#define BS7_SOFT 0.22f
#define BS7_REACH 4.0f
// Henyey-Greenstein anisotropy of their medium.
#define BS7_G 0.32f
// World units per study unit for the medium texture, and their drift (study units per second along x).
#define BS7_UNIT_WU 100.0f
#define BS7_DRIFT 0.08f
// Side-on brightness match: the line integral of cone x falloff equals the stock Gaussian shaft's (test pins it within 2 %).
#define BS7_GAIN 1.814f

BS7_INLINE float bs7Clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
BS7_INLINE float bs7Smooth(float e0, float e1, float x) {
    float t = bs7Clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}
BS7_INLINE float bs7Mix(float a, float b, float t) { return a + (b - a) * t; }

// Cross-section at `across` core widths off the aim (0 on the axis, 0 from 1.80 out).
BS7_INLINE float bs7Cone(float across) {
    float a = BS7_COS((across < 2.0f ? across : 2.0f) * BS7_CORE_RAD);
    return BS7_OUTER_WEIGHT * bs7Smooth(BS7_OUTER_LO, BS7_OUTER_HI, a) + BS7_INNER_WEIGHT * bs7Smooth(BS7_INNER_LO, BS7_INNER_HI, a);
}

// Along the beam: range = distance / reach (0 at the lamp, 1 at the reach sphere); 1 at the lamp.
BS7_INLINE float bs7Falloff(float range) {
    float r = BS7_REACH * range;
    return BS7_SOFT / (BS7_SOFT + r * r) * (1.0f - bs7Smooth(0.6f, 1.0f, range));
}

// 00_common.glsl lattice: an integer-cell hash in [0, 1).
BS7_INLINE float bs7Lattice(float x, float y, float z) {
    BS7_UINT cx = BS7_UINT(int(x));
    BS7_UINT cy = BS7_UINT(int(y));
    BS7_UINT cz = BS7_UINT(int(z));
    BS7_UINT h = cx * 1597334677u + cy * 3812015801u + cz * 2798796415u;
    h = (h ^ (h >> 16u)) * 2246822519u;
    return float((h ^ (h >> 13u)) >> 8u) / 16777216.0f;
}

// 00_common.glsl grain: trilinear value noise with a smoothstep fade.
BS7_INLINE float bs7Grain(float x, float y, float z) {
    float ix = BS7_FLOOR(x), iy = BS7_FLOOR(y), iz = BS7_FLOOR(z);
    float fx = x - ix, fy = y - iy, fz = z - iz;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    fz = fz * fz * (3.0f - 2.0f * fz);
    float v0 = bs7Mix(bs7Lattice(ix, iy, iz), bs7Lattice(ix + 1.0f, iy, iz), fx);
    float v1 = bs7Mix(bs7Lattice(ix, iy + 1.0f, iz), bs7Lattice(ix + 1.0f, iy + 1.0f, iz), fx);
    float v2 = bs7Mix(bs7Lattice(ix, iy, iz + 1.0f), bs7Lattice(ix + 1.0f, iy, iz + 1.0f), fx);
    float v3 = bs7Mix(bs7Lattice(ix, iy + 1.0f, iz + 1.0f), bs7Lattice(ix + 1.0f, iy + 1.0f, iz + 1.0f), fx);
    return bs7Mix(bs7Mix(v0, v1, fy), bs7Mix(v2, v3, fy), fz);
}

// 00_common.glsl billow: three octaves, weights sum to 1.
BS7_INLINE float bs7Billow(float x, float y, float z) {
    return 0.56f * bs7Grain(x, y, z) + 0.29f * bs7Grain(x * 2.07f + 3.1f, y * 2.07f + 3.1f, z * 2.07f + 3.1f) +
           0.15f * bs7Grain(x * 4.19f - 2.8f, y * 4.19f - 2.8f, z * 4.19f - 2.8f);
}

// Their medium density relative to its mean, at a world position (wu) and scene time (s): 0.66 .. 1.34.
BS7_INLINE float bs7Density(float wx, float wy, float wz, float seconds) {
    float s = 3.0f / BS7_UNIT_WU;
    return (0.31f + 0.32f * bs7Billow(wx * s + BS7_DRIFT * seconds, wy * s, wz * s)) / 0.47f;
}

#ifdef __cplusplus
}   // namespace mc2beam07
#endif
#undef BS7_INLINE
#undef BS7_UINT
#undef BS7_COS
#undef BS7_FLOOR
#endif
