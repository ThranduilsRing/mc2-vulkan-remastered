// WATER-ATOLL (visual_tuning.json key waterAtoll, per map): the sea of value 5 round an atoll. 0 = off, 1 = calm ripples, 2 = the same with
// stronger ripples; below 1 the swell is lower. The surface shows itself only through what it mirrors: sky and sun, torn into small pieces by dense fine
// ripples, with a soft parallel swell that shows inside the glint. Wide, cloudy shallows. No drawn crests, no foam but that of the surf on the beaches.
//
// The lagoon and the reef are where the map's land closes a basin in, not at a distance from the shore: water_shore_surface.comp.slang bakes two
// smooth fields once per map load, `enclosed` (how much of the horizon is land) and `open` (how much of the incoming swell reaches the place).
// No wave, foam line or colour step takes its phase from shore distance or depth (scripts/tests/test_water_no_shore_phase.py). Every value is a
// pure function of world position and the shader clock, so nothing crawls when the camera moves.
// Needs gs_noise2 / gs_hash (terrain/water_reactive.slang).
#ifndef MC2_WATER_ATOLL_SLANG
#define MC2_WATER_ATOLL_SLANG
#include "water_atoll_swell.slang"

static const float  AT_REEF   = 0.57;     // enclosure at the reef line

// Noise on axes turned by 37 degrees: hides the square cells of gs_noise2 when two octaves are summed.
float atNoise(float2 p) { return gs_noise2(float2(0.7986 * p.x - 0.6018 * p.y, 0.6018 * p.x + 0.7986 * p.y)); }

struct AtollPlace {
    float lagoon;   // 0 open sea .. 1 the bottom has risen to the reef and the lagoon behind it
    float open;    // 0 sheltered .. 1 the swell arrives unhindered
};
// enclosed: xy = its gradient per wu, z = value. The reef line wanders with noise fixed to the sea bed; deep passes cut through it.
AtollPlace atPlace(float2 wp, float3 enclosed, float open) {
    AtollPlace a; a.lagoon = 0.0; a.open = open;
    float e =enclosed.z + 0.055 * (atSoft(wp / 900.0 + 2.7) - 0.5) - AT_REEF;
    float inner = smoothstep(0.03, 0.13, e);              // well inside the ring: no reef, no pass, and the gradient there means nothing
    // wu from the reef line, + inside. The floor under the gradient keeps a flat spot of the field from reading as far away: no holes, no rings.
    float off = e / lerp(sqrt(dot(enclosed.xy, enclosed.xy) + 9.0e-8), 1.0e-4, inner);
    if (off < -500.0) return a;                           // open sea: the noise below moves the line by 115 wu at most, the slope is 380 wu long
    if (inner >= 1.0) { a.lagoon = 1.0; return a; }       // lagoon: past the apron (off > 1300)
    float bend = atNoise(wp / 260.0 + 11.3) - 0.5;
    off += 170.0 * bend + 60.0 * (gs_noise2(wp / 73.0 + 4.1) - 0.5);
    // Passes are winding channels that run with the swell. They cut the reef from the sea side and end behind it, so none closes into a hole.
    float pass = smoothstep(0.22, 0.38, gs_noise2(float2((dot(wp, float2(-AT_DIR.y, AT_DIR.x)) + 260.0 * bend) / 420.0 + 31.0, dot(wp, AT_DIR) / 2600.0 + 7.0)));
    pass = max(pass, smoothstep(60.0, 300.0, off));
    float in_ = off - 430.0 * (1.0 - pass);
    a.lagoon = smoothstep(-lerp(110.0, 380.0, atSoft(wp / 520.0 + 19.0)), 110.0, in_);   // a steep wall here, a long slope there
    return a;
}

// The shallows: x = how much of the deep water's colour gives way to turquoise, y = how much of that to the pale yellow-green over sand. Wide,
// monotone ramps of the soft depth (no phase); three noises fixed to the sea bed make them uneven in width and cloudy, so no rim follows a shore.
float2 atShallow(float2 wp, AtollPlace a, float enclosed, float softDepth) {
    float wide = atSoft(float2(0.42 * wp.x + 0.907 * wp.y, 0.42 * wp.y - 0.907 * wp.x) / 760.0 + 5.1), push = 1.1 * (wide - 0.5);
    float bank = atSoft(float2(0.80 * wp.x - 0.60 * wp.y, 0.60 * wp.x + 0.80 * wp.y) / 330.0 + float2(1.7 + push, 1.7 - push));
    float bay = a.lagoon * smoothstep(0.50, 1.0, enclosed + 0.11 * (wide + bank - 1.0));
    float beach = 0.0;
    if (softDepth < 300.0) {
        float cloud = 0.6 * gs_noise2(wp / 122.0 + 3.0) + 0.4 * gs_noise2(float2(0.8 * wp.x - 0.6 * wp.y, 0.6 * wp.x + 0.8 * wp.y) / 47.0);
        float reach = lerp(60.0, 215.0, smoothstep(0.15, 0.85, wide)) * lerp(0.50, 1.0, smoothstep(0.55, 0.85, enclosed));
        float bare = lerp(0.12 + 0.88 * smoothstep(0.38, 0.66, 0.65 * bank + 0.35 * cloud), 1.0, smoothstep(0.66, 0.90, enclosed));   // outer coasts: long stretches have no pale water at all
        beach = 1.0 - smoothstep(-25.0, reach, softDepth + 60.0 * (bank - 0.5) + 55.0 * (cloud - 0.5)); beach *= bare;
    }
    return float2(saturate(0.85 * smoothstep(0.0, 0.62, beach) + 0.42 * bay), smoothstep(0.58, 1.05, beach));
}
// Scattered light of the shallows: a muted turquoise, and pale yellow-green where the sand lies just below.
static const float3 AT_K        = float3(0.074, 0.040, 0.039);   // absorption per wu: a little clearer than the open sea, so the sand shows at the edge
static const float3 AT_SHALLOW  = float3(0.112, 0.246, 0.246);
static const float3 AT_PALE     = float3(0.232, 0.338, 0.258);

// The sky in the water: broad, irregular patches of light, 0 = dark, clear water .. 1 = bright sky. They lie on the water and drift with the wind (they
// do not slide along with the camera). shift: how far the slopes of swell and ripples throw the reflection aside (wu); it tears the edges.
float atSky(float2 wp, float time, float2 shift) {
    float2 p = wp - AT_DIR * (9.0 * time) + shift;
    p = float2(dot(p, float2(-AT_DIR.y, AT_DIR.x)) * 0.72, dot(p, AT_DIR));
    float n = 0.52 * gs_noise2(p / 760.0 + 3.7) + 0.30 * gs_noise2(float2(0.8 * p.x - 0.6 * p.y, 0.6 * p.x + 0.8 * p.y) / 320.0 + 9.2)
            + 0.18 * gs_noise2(float2(0.6 * p.x + 0.8 * p.y, 0.6 * p.y - 0.8 * p.x) / 118.0 + 1.4);
    return smoothstep(0.34, 0.68, n);
}
#endif
