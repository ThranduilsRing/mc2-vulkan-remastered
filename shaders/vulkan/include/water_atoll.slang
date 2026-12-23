// WATER-ATOLL (visual_tuning.json key waterAtoll, per map): the sea of value 5 round an atoll. 0 = off, 1 = quiet (muted, clear shallows over
// sand), 2 = the same one step warmer; below 1 the waves are smaller. Waves in true scale come from ONE direction over the open sea and break in
// short, thin, moving pieces where the bottom rises; the bays get smaller ones. Deep water keeps the colour of value 5.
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
    float reef;     // 1 on the crest of the reef, 0 away from it; broken by passes
    float apron;    // 1 on the sand just behind the reef
    float surf;     // 1 on the outer edge of the reef, where the swell breaks
    float open;    // 0 sheltered .. 1 the swell arrives unhindered
};
// enclosed: xy = its gradient per wu, z = value. The reef line wanders with noise fixed to the sea bed; deep passes cut through it.
AtollPlace atPlace(float2 wp, float3 enclosed, float open) {
    AtollPlace a; a.lagoon = 0.0; a.reef = 0.0; a.surf = 0.0; a.apron = 0.0; a.open = open;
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
    a.reef = smoothstep(-70.0, 30.0, in_) * (1.0 - smoothstep(90.0, 230.0, in_)) * pass;
    a.surf = smoothstep(-110.0, -20.0, in_) * (1.0 - smoothstep(80.0, 420.0, in_)) * pass;     // the white water runs on over the flat behind the edge
    a.apron = smoothstep(90.0, 230.0, in_) * (1.0 - smoothstep(380.0, 1150.0, in_));
    return a;
}

// How the water looks at this place, 0 = the dark open sea of value 5 .. 1 = clear shallows over sand. The map's own bed drops to a flat 150 wu
// close to every beach, so the shallows are widened here: by the soft depth near the beach and by how far the land closes a bay in. Both are wide,
// monotone ramps (no phase), and noise fixed to the sea bed keeps them from following the shore.
float atShallow(float2 wp, AtollPlace a, float enclosed, float softDepth) {
    float wide = atSoft(float2(0.42 * wp.x + 0.907 * wp.y, 0.42 * wp.y - 0.907 * wp.x) / 1150.0 + 5.1), push = 1.1 * (wide - 0.5);
    float bank = 0.5 * wide + 0.5 * atSoft(float2(0.80 * wp.x - 0.60 * wp.y, 0.60 * wp.x + 0.80 * wp.y) / 420.0 + float2(1.7 + push, 1.7 - push));
    float beach = 1.0 - smoothstep(-20.0, 165.0, softDepth + 70.0 * (bank - 0.5));
    beach *= lerp(0.10, 1.0, smoothstep(0.62, 0.84, enclosed));   // an open coast falls off steeply: no pale rim round an island
    float bay = a.lagoon * smoothstep(0.50, 1.0, enclosed + 0.22 * (bank - 0.5));
    return saturate(0.75 * beach + 0.45 * bay);
}
// Scattered light of the shallows: a muted teal over sand. warm: 0 = quiet, 1 = one step warmer and clearer.
static const float3 AT_K        = float3(0.074, 0.040, 0.039);   // absorption per wu: a little clearer than the open sea, so the sand shows at the edge
static const float3 AT_SHALLOW  = float3(0.118, 0.248, 0.255);
static const float3 AT_SHALLOW2 = float3(0.120, 0.300, 0.305);
#endif
