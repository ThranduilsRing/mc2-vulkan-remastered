// WATER-ATOLL (visual_tuning.json key waterAtoll, per map; 0 = off): the sea of value 5 as an atoll. A clear, pale lagoon over sand with dark
// coral patches, a reef edge where the bottom drops, deep blue outside. A few long swells come from ONE direction over the open sea, rise at
// the reef and break there in short moving pieces; inside the lagoon the water is calm. The strength scales the swell (1 = "a few").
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

// Where the view ray meets the shallow floor: a small shift away from the camera, bent by the ripples where a pixel can still show them.
float2 atRefract(float2 wp, float3 toEye, float2 slope, float footprint) {
    return wp - toEye.xy / max(toEye.z, 0.35) * 5.0 + slope * (26.0 * (1.0 - smoothstep(2.0, 9.0, footprint)));
}
// The bottom that shows through the lagoon. The map's own sea bed is a flat floor 150 wu down there, so the lagoon floor is made up: sand banks
// and deeper basins with coral patches, a sand apron behind the reef and the reef crest itself. depth: its depth (wu). rgb: its colour.
float4 atFloor(float2 wp, AtollPlace a, float footprint) {
    // Two layers on turned axes, the small one pushed about by the large one: banks and basins without a grid.
    float wide = atSoft(float2(0.42 * wp.x + 0.907 * wp.y, 0.42 * wp.y - 0.907 * wp.x) / 1150.0 + 5.1), push = 1.1 * (wide - 0.5);
    float big = 0.52 * wide + 0.48 * atSoft(float2(0.80 * wp.x - 0.60 * wp.y, 0.60 * wp.x + 0.80 * wp.y) / 390.0 + float2(1.7 + push, 1.7 - push));
    float mid = atSoft(float2(0.31 * wp.x + 0.95 * wp.y, 0.31 * wp.y - 0.95 * wp.x) / 165.0 + float2(17.0 - push, 17.0 + push));
    float cut = lerp(0.70, 0.53, smoothstep(0.30, 0.62, big)) + 0.06 * a.apron;   // patches gather in the deeper parts, the banks are bare sand
    // The two small noises cost the most, so they are read only where they can make coral: elsewhere even their highest value stays under the cut.
    bool built = a.reef > 0.0 || a.apron > 0.0;
    float fine = 0.5, grain = 0.5;
    if (built || 0.44 * mid + 0.56 > cut) fine = lerp(atNoise(wp / 58.0 + 3.0), 0.5, smoothstep(14.0, 44.0, footprint));
    float heads = 0.44 * mid + 0.33 * fine;
    if (built || heads + 0.23 > cut) grain = lerp(gs_noise2(wp / 19.0 + 9.0), 0.5, smoothstep(4.0, 14.0, footprint));
    heads += 0.23 * grain;
    float depth = lerp(9.0, 42.0, smoothstep(0.14, 0.84, big)) + 6.0 * (mid - 0.5);
    depth = lerp(depth, 8.0 + 5.0 * (fine - 0.5), 0.85 * a.apron);
    float coral = smoothstep(cut, cut + 0.16, heads);
    depth = lerp(depth - 5.0 * coral, 3.0 + 2.0 * fine, a.reef);
    coral = lerp(coral, smoothstep(0.30, 0.62, heads), a.reef);
    float3 sand = float3(0.76, 0.72, 0.60) * (0.88 + 0.24 * mid);
    float3 rock = lerp(float3(0.085, 0.090, 0.060), float3(0.27, 0.21, 0.13), grain);
    return float4(lerp(sand, rock, 0.80 * coral), max(depth, 2.0));
}
static const float3 AT_K     = float3(0.058, 0.0170, 0.0130);   // absorption of clear tropical water per wu: red goes first, blue last
static const float3 AT_DEEP  = float3(0.010, 0.070, 0.142);    // light scattered back by the open sea
static const float3 AT_SHELF = float3(0.046, 0.172, 0.192);     // and over the shelf and the lagoon
#endif
