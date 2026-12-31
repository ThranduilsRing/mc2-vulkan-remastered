// terrain_base_ground.slang -- GroundRockLook bit 524288: open ground without hard two-tone flakes. Own file; drawing only.
//
// The base ratio max(N.L, floor) / macro N.L, clamped to .5 .. 1.5, puts strong detail normals on one of its two ends: two
// flat tones with a hard edge, worst under a low sun (small divisor). Here a low sun takes less of the detail's swing, the
// ratio rolls off smoothly instead of stopping, and cast shade gets a weak sky relief. The same bit replaces the rippled dirt
// layer (data/terrain_layers/baked_ground/, loaded by terrtxm2_load.cpp); its D layers carry a lightness grain in B.
#include "glsl_compat.slang"

bool bgOn() { return TS_baseGround; }

float bgSunRelief(float nl, float macroNl, float macroFloored, float sunZ) {
    const float reach = 0.45;
    const float gain = clamp(sunZ / 0.7, 0.45, 1.0);
    const float d = gain * (nl - macroNl) / macroFloored;
    return 1.0 + reach * tanh(d / reach);
}

// shadow: 1 = open sun, about .4 and under = full shade.
float bgInShade(float sunRelief, float3 N, float3 macroN, float shadow) {
    const float sky = clamp(1.0 + 0.7 * (N.z - macroN.z), 0.86, 1.08);
    return lerp(sky, sunRelief, smoothstep(0.45, 0.95, shadow));
}
