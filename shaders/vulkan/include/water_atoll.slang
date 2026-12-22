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
#include "water_atoll_field.slang"

static const float  AT_GAP    = 760.0;    // mean distance between two swells (wu); the crests sit unevenly in it
static const float  AT_SPEED  = 62.0;     // wu/s: a deep-water wave of that length
static const float  AT_FRONT  = 74.0, AT_BACK = 170.0;    // widths (wu): steep face ahead of the crest, long back behind it
static const float  AT_HEIGHT = 30.0;    // crest height (wu) at strength 1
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
    AtollPlace a;
    float e = enclosed.z + 0.055 * (gs_noise2(wp / 900.0 + 2.7) - 0.5) - AT_REEF;
    float inner = smoothstep(0.03, 0.13, e);              // well inside the ring: no reef, no pass, and the gradient there means nothing
    float off = e / max(lerp(length(enclosed.xy), 1.0e-4, inner), 1.0e-4);     // wu from the reef line, + inside
    off += 170.0 * (atNoise(wp / 260.0 + 11.3) - 0.5) + 60.0 * (gs_noise2(wp / 73.0 + 4.1) - 0.5);
    // Passes are channels that run with the swell, so they open to the sea and never close into a round hole.
    float pass = max(smoothstep(0.22, 0.38, gs_noise2(float2(dot(wp, float2(-AT_DIR.y, AT_DIR.x)) / 420.0 + 31.0, dot(wp, AT_DIR) / 2600.0 + 7.0))), inner);
    float in_ = off - 430.0 * (1.0 - pass);
    a.lagoon = smoothstep(-lerp(110.0, 380.0, gs_noise2(wp / 520.0 + 19.0)), 110.0, in_);   // a steep wall here, a long slope there
    a.reef = smoothstep(-70.0, 30.0, in_) * (1.0 - smoothstep(90.0, 230.0, in_)) * pass;
    a.surf = smoothstep(-110.0, -20.0, in_) * (1.0 - smoothstep(30.0, 170.0, in_)) * pass;
    a.apron = smoothstep(90.0, 230.0, in_) * (1.0 - smoothstep(380.0, 1150.0, in_));
    a.open = open;
    return a;
}

struct AtollSwell {
    float2 slope;   // surface slope of the swell
    float crest;    // 0..1 height of the crest at this pixel, strength included
    float since;    // seconds since the last crest passed
    float power;    // 0..1 size of that crest here
    float n;        // its number
};
// The swell field: crest n sits at an uneven place in its own gap, has its own size and its own stretch along the crest line, so there are
// never two alike in a row. rise: extra height over the reef.
AtollSwell atSwell(float2 wp, float time, float strength, float rise, float footprint) {
    AtollSwell r; r.slope = float2(0.0); r.crest = 0.0; r.since = 1e3; r.power = 0.0; r.n = 0.0;
    float across = dot(wp, float2(-AT_DIR.y, AT_DIR.x));
    float along = dot(wp, AT_DIR) + 230.0 * (gs_noise2(wp / 1900.0 + 2.3) - 0.5) + 70.0 * (gs_noise2(wp / 430.0 + 8.1) - 0.5);
    float x = along / AT_GAP - time * (AT_SPEED / AT_GAP);
    float cell = floor(x);
    float shoal = lerp(1.0, 0.72, rise);                  // over the reef: shorter and higher
    float keep = 1.0 - smoothstep(14.0, 46.0, footprint);
    for (int i = 0; i < 2; ++i) {                          // the crest of this gap, and the one ahead whose back reaches in here
        float n = cell + float(i);
        float at = n + 0.5 + 0.56 * (gs_hash(float2(n, 11.0)) - 0.5);
        float d = (x - at) * AT_GAP + 120.0 * (gs_noise2(float2(across / 700.0 + 3.1 * n, 1.7 * n)) - 0.5);   // > 0: the crest has still to come; each one is bent its own way
        float size = lerp(0.16, 1.0, smoothstep(0.62 - 0.32 * strength, 0.95 - 0.32 * strength, gs_hash(float2(n, 23.0))));
        size *= smoothstep(0.26, 0.60, gs_noise2(float2(across / 980.0 + 7.3 * n, 3.7 * n)));
        // A sharp crest with a dark face ahead and a lighter back, flat in between, as steep swell has.
        float w = (d > 0.0 ? AT_FRONT : AT_BACK) * shoal, q = sqrt(d * d / (w * w) + 0.05);
        float h = size * exp(-1.5 * q) * (1.0 - smoothstep(60.0, 105.0, d));
        r.slope += AT_DIR * (-1.5 * d / (w * w * q) * h);
        r.crest += h;
        if (d <= 0.0 && -d / AT_SPEED < r.since) { r.since = -d / AT_SPEED; r.power = size; r.n = n; }
    }
    float height = AT_HEIGHT * strength * lerp(1.0, 1.7, rise) * keep;
    r.slope *= height;
    r.crest *= keep * strength;
    return r;
}

// Foam cover (0..1) of a swell that breaks on the reef: short pieces of the crest line, moving with it, gone a few seconds later.
float2 atBreak(float2 wp, float time, AtollSwell s, float weight) {
    if (weight <= 0.02) return float2(0.0);
    float across = dot(wp, float2(-AT_DIR.y, AT_DIR.x)), along = dot(wp, AT_DIR);
    float ragged = 0.42 * gs_noise2(wp / 34.0 + s.n * 3.1) + 0.16 * gs_noise2(wp / 11.0);     // seconds the crest runs late here
    // Between two swells small waves keep the reef edge awake: short thin lines, each with its own place along the reef.
    float u = along / 105.0 + 0.35 * gs_noise2(wp / 160.0 + 5.5) - 0.33 * time - 0.3 * ragged, k = floor(u), f = u - k;
    float here = smoothstep(0.62, 0.78, gs_noise2(float2(across / 145.0 + 7.1 * k, 3.3 * k)));
    float small = 0.75 * weight * here * smoothstep(0.55, 0.90, f) * (1.0 - smoothstep(0.93, 1.0, f));
    // The swell itself: a white line along the crest, broken into pieces, and the lace it leaves behind.
    float piece = smoothstep(0.30, 0.50, gs_noise2(float2(across / 230.0 + 5.3 * s.n, along / 900.0 + 23.7 * s.n)));
    float t = s.since - ragged;
    float b = weight * piece * saturate(1.8 * s.power) * smoothstep(0.0, 0.10, t);
    float fresh = b * exp(-1.6 * max(t - 0.25, 0.0));
    return float2(max(small, max(fresh, 0.55 * b * exp(-0.22 * max(t, 0.0)))), max(fresh, 0.8 * small));
}

// Where the view ray meets the shallow floor: a small shift away from the camera, bent by the ripples where a pixel can still show them.
float2 atRefract(float2 wp, float3 toEye, float2 slope, float footprint) {
    return wp - toEye.xy / max(toEye.z, 0.35) * 5.0 + slope * (26.0 * (1.0 - smoothstep(2.0, 9.0, footprint)));
}
// The bottom that shows through the lagoon. The map's own sea bed is a flat floor 150 wu down there, so the lagoon floor is made up: sand banks
// and deeper basins with coral patches, a sand apron behind the reef and the reef crest itself. depth: its depth (wu). rgb: its colour.
float4 atFloor(float2 wp, AtollPlace a, float footprint) {
    float big = 0.65 * atNoise(wp / 1150.0 + 5.1) + 0.35 * gs_noise2(wp / 390.0 + 1.7);
    float mid = gs_noise2(wp / 175.0 + 17.0);
    float fine = lerp(atNoise(wp / 58.0 + 3.0), 0.5, smoothstep(14.0, 44.0, footprint));
    float grain = lerp(gs_noise2(wp / 19.0 + 9.0), 0.5, smoothstep(4.0, 14.0, footprint));
    float depth = lerp(9.0, 42.0, smoothstep(0.22, 0.74, big)) + 6.0 * (mid - 0.5);
    depth = lerp(depth, 8.0 + 5.0 * (fine - 0.5), 0.85 * a.apron);
    float heads = 0.44 * mid + 0.33 * fine + 0.23 * grain;
    float cut = lerp(0.70, 0.53, smoothstep(0.30, 0.62, big)) + 0.06 * a.apron;   // patches gather in the deeper parts, the banks are bare sand
    float coral = smoothstep(cut, cut + 0.16, heads);
    depth = lerp(depth - 5.0 * coral, 3.0 + 2.0 * fine, a.reef);
    coral = lerp(coral, smoothstep(0.30, 0.62, heads), a.reef);
    float3 sand = float3(0.76, 0.72, 0.60) * (0.88 + 0.24 * mid);
    float3 rock = lerp(float3(0.085, 0.090, 0.060), float3(0.27, 0.21, 0.13), grain);
    return float4(lerp(sand, rock, 0.80 * coral), max(depth, 2.0));
}
static const float3 AT_K     = float3(0.058, 0.0170, 0.0130);   // absorption of clear tropical water per wu: red goes first, blue last
static const float3 AT_DEEP  = float3(0.010, 0.070, 0.142);    // light scattered back by the open sea
static const float3 AT_SHELF = float3(0.030, 0.180, 0.205);     // and over the shelf and the lagoon
#endif
