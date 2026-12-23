// WATER-ATOLL: the swell and the wind ripples of the atoll sea, as slopes; nothing here draws a crest or foam. World position and the shader clock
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

// The wind ripples: four sizes of gradient noise (about 0.4, 1, 2.5 and 6 m from crest to crest), each running in its own direction at the speed of real waves
// of that size, so that the pattern never repeats and never slides along as one piece. Calculated, no texture.
static const float4 AT_RIP[4] = {   // xy = direction, z = cell (wu), w = crest length / cell
    float4(-0.2037, 0.9790, 1.2, 1.2),
    float4(0.8503, 0.5262, 2.9, 1.3),
    float4(0.1262, 0.9920, 7.0, 1.45),
    float4(0.6327, 0.7744, 17.0, 1.7)
};
static const float4 AT_RIP_SLOPE = float4(0.0944, 0.1073, 0.0987, 0.0730);   // slope of each size
static const float4 AT_RIP_SPEED = float4(2.6, 4.2, 6.7, 10.6);   // wu per second
static const float4 AT_RIP_VAR   = float4(0.001640, 0.001990, 0.001561, 0.000778);   // variance of the slope per axis
float2 atGrad(int2 i) {
    uint h = uint(i.x) * 1597334677u ^ uint(i.y) * 3812015801u;
    h = (h ^ (h >> 15)) * 2654435769u; h ^= h >> 13; h *= 1540483477u; h ^= h >> 16;
    return float2(float(h & 0xffffu), float(h >> 16)) / 32767.5 - 1.0;
}
// Slope of gradient noise with a cell of 1.
float2 atNoiseSlope(float2 p) {
    float2 c = floor(p), f = p - c, u = f * f * (3.0 - 2.0 * f), du = 6.0 * f * (1.0 - f); int2 i = int2(c);
    float2 ga = atGrad(i), gb = atGrad(i + int2(1, 0)), gc = atGrad(i + int2(0, 1)), gd = atGrad(i + int2(1, 1));
    float a = dot(ga, f), b = dot(gb, f - float2(1.0, 0.0)), d = dot(gc, f - float2(0.0, 1.0)), e = dot(gd, f - float2(1.0, 1.0));
    return ga + u.x * (gb - ga) + u.y * (gc - ga) + u.x * u.y * (ga - gb - gc + gd) + du * (float2(b, d) - a + float2(u.y, u.x) * (a - b - d + e));
}
struct AtollRipple {
    float2 slope;
    float seen;   // variance of the slope per axis that the pixels still show
    float lost;   // and what is too fine for them: it widens the glint instead
};
// gain: 1 = a light breeze. footprint: size of a pixel on the water (wu); a size fades out before its waves get smaller than about two pixels.
AtollRipple atRipple(float2 wp, float time, float gain, float footprint) {
    AtollRipple r; r.slope = float2(0.0, 0.0); r.seen = 0.0; r.lost = 0.0;
    gain *= lerp(0.70, 1.25, atSoft(wp / 800.0 + 4.2));   // gusts
    [[unroll]] for (int i = 0; i < 4; ++i) {
        float4 k = AT_RIP[i];
        float keep = 1.0 - smoothstep(0.34 * k.z, 0.85 * k.z, footprint), v = gain * gain * AT_RIP_VAR[i];
        if (keep > 0.0) {
            float2 side = float2(-k.y, k.x);
            float2 g = atNoiseSlope(float2(dot(wp, side) / (k.z * k.w), (dot(wp, k.xy) - AT_RIP_SPEED[i] * time) / k.z) + 17.3 * float(i));
            r.slope += (keep * gain * AT_RIP_SLOPE[i]) * (k.xy * g.y + side * (g.x / k.w));
        }
        r.seen += keep * keep * v; r.lost += (1.0 - keep * keep) * v;
    }
    return r;
}
#endif
