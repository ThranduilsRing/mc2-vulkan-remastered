// WATER-ATOLL: the swell of the atoll sea, as slopes; nothing here draws a crest or foam. World position and the shader clock
// only. tests/unit/test_shore_surf.cpp compiles this file and checks that nothing jumps.
#ifndef MC2_WATER_ATOLL_SWELL_SLANG
#define MC2_WATER_ATOLL_SWELL_SLANG
#include "water_atoll_field.slang"

// True scale: 1 wu = 0.2 m, a mech is 60 wu tall. Six long waves of 105 to 194 wu (21 to 39 m) and three short, low ones run within 9 degrees of ONE
// direction, each at the speed of a real wave of its length: soft, close, roughly parallel ridges that never cross. Half of them are lower than 1.5 wu
// (0.3 m), one in a hundred is higher than 4.5 wu (0.9 m), the largest is 6.5 wu (1.3 m), and 9 wu (1.8 m) where the bottom comes up.
static const float4 AT_WAVE[9] = {   // xy = wave vector (1/wu), z = share, w = turns per second times 2 pi
    float4(0.014497, 0.039299, 0.85, 1.4334),   // 150 wu, +1.0 deg
    float4(0.016345, 0.031738, 0.75, 1.3233),   // 176 wu, -6.0 deg
    float4(0.012425, 0.045579, 0.75, 1.5222),   // 133 wu, +6.0 deg
    float4(0.027052, 0.046391, 0.55, 1.6230),   // 117 wu, -9.0 deg
    float4(0.006871, 0.031650, 0.60, 1.2604),   // 194 wu, +9.0 deg
    float4(0.024576, 0.054561, 0.42, 1.7132),   // 105 wu, -3.0 deg
    float4(0.015868, 0.073097, 0.20, 1.9154),   // 84 wu, +9.0 deg
    float4(0.046514, 0.083063, 0.14, 2.1609),   // 66 wu, -8.0 deg
    float4(0.040614, 0.116313, 0.10, 2.4582)   // 51 wu, +2.0 deg
};
static const float AT_LIFT  = 0.92;      // half the height of a wave of share 1 (wu)
static const float AT_RISE  = 1.4;       // times this in the shallows

// Smooth 0..1 fields for wide shapes only: bent sines, a third of the cost of gs_noise2. p in bumps, like its cells.
float atSoft(float2 p) {
    return 0.5 + 0.21 * (sin(2.3 * p.x + 1.9 * sin(1.7 * p.y + 0.6)) + sin(2.1 * p.y + 1.9 * sin(1.9 * p.x + 2.1)));
}
struct AtollSwell {
    float2 slope;       // surface slope of the swell
    float crest;        // height of the surface here, about -1 (trough) .. 1 (crest)
};
// rise: 0..1 extra height where the bottom comes up.
AtollSwell atSwell(float2 wp, float time, float strength, float rise, float footprint) {
    AtollSwell r;
    float2 p = wp + AT_DIR * (62.0 * (atSoft(wp / 1100.0 + 2.3) - 0.5));       // the crests bend by 3 degrees at most
    float z = 0.0; float2 g = float2(0.0, 0.0);
    [[unroll]] for (int i = 0; i < 9; ++i) {
        float a = dot(p, AT_WAVE[i].xy) - AT_WAVE[i].w * time + 1.7 * float(i * i);
        z += AT_WAVE[i].z * cos(a); g -= AT_WAVE[i].xy * (AT_WAVE[i].z * sin(a));
    }
    // Somewhat calmer and livelier patches drift by at half the speed of the waves, like the sets of a real swell.
    float2 set = wp - AT_DIR * (17.0 * time);
    set = float2(dot(set, float2(-AT_DIR.y, AT_DIR.x)) / 150.0, dot(set, AT_DIR) / 260.0);
    strength *= lerp(0.50, 1.0, smoothstep(0.22, 0.80, atSoft(set + 3.3))) * lerp(0.65, 1.0, smoothstep(0.30, 0.70, atSoft(wp / 900.0 + 7.1)));
    strength *= lerp(1.0, AT_RISE, rise) * (1.0 - smoothstep(5.0, 22.0, footprint));
    r.slope = g * (AT_LIFT * strength);
    r.crest = 0.4 * strength * z;
    return r;
}

// Gusts: how strong the wind waves (water_wave_tile.slang) stand at a place.
float atGust(float2 wp) { return lerp(0.70, 1.25, atSoft(wp / 800.0 + 4.2)); }
#endif
