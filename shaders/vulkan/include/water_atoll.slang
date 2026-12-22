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

static const float  AT_GAP    = 640.0;    // mean distance between two swells (wu); the crests sit unevenly in it
static const float  AT_SPEED  = 55.0;     // wu/s: a deep-water wave of that length
static const float  AT_FRONT  = 44.0, AT_BACK = 105.0;    // half widths (wu): steep face ahead of the crest, long back behind it
static const float  AT_HEIGHT = 9.0;      // crest height (wu) at strength 1
static const float  AT_REEF   = 0.57;     // enclosure at the reef line
static const float  AT_REEF_W = 120.0;    // half width of the reef crest (wu)

struct AtollPlace {
    float lagoon;   // 0 open sea .. 1 inside the reef
    float reef;     // 1 on the crest of the reef, 0 away from it; broken by passes
    float open;     // 0 sheltered .. 1 the swell arrives unhindered
};
// enclosed: xy = its gradient per wu, z = value. The reef line wanders with noise fixed to the sea bed.
AtollPlace atPlace(float2 wp, float3 enclosed, float open) {
    AtollPlace a;
    float wander = 0.13 * (gs_noise2(wp / 830.0 + 2.7) - 0.5) + 0.05 * (gs_noise2(wp / 210.0 + 11.3) - 0.5);
    float e = enclosed.z + wander - AT_REEF;
    float off = e / max(length(enclosed.xy), 1.2e-4);     // wu from the reef line, + inside
    a.lagoon = smoothstep(-150.0, 330.0, off);
    float pass = smoothstep(0.24, 0.46, gs_noise2(wp / 470.0 + 31.0));   // gaps where boats get in
    a.reef = (1.0 - smoothstep(0.35 * AT_REEF_W, 1.6 * AT_REEF_W, abs(off + 40.0))) * pass;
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
    float along = dot(wp, AT_DIR) + 230.0 * (gs_noise2(wp / 1900.0 + 2.3) - 0.5) + 60.0 * (gs_noise2(wp / 430.0 + 8.1) - 0.5);
    float x = along / AT_GAP - time * (AT_SPEED / AT_GAP);
    float cell = floor(x);
    float shoal = lerp(1.0, 0.72, rise);                  // over the reef: shorter and higher
    float keep = 1.0 - smoothstep(14.0, 46.0, footprint);
    for (int i = 0; i < 2; ++i) {                          // the crest of this gap, and the one ahead whose back reaches in here
        float n = cell + float(i);
        float at = n + 0.5 + 0.56 * (gs_hash(float2(n, 11.0)) - 0.5);
        float d = (x - at) * AT_GAP;                       // > 0: the crest has still to come
        float size = lerp(0.16, 1.0, smoothstep(0.62 - 0.32 * strength, 0.95 - 0.32 * strength, gs_hash(float2(n, 23.0))));
        size *= smoothstep(0.22, 0.62, gs_noise2(float2(across / 1250.0 + 7.3 * n, 3.7 * n)));
        float w = (d > 0.0 ? AT_FRONT : AT_BACK) * shoal;
        float h = size * exp(-(d * d) / (w * w));
        r.slope += AT_DIR * (-2.0 * d / (w * w) * h);
        r.crest += h;
        if (d <= 0.0 && -d / AT_SPEED < r.since) { r.since = -d / AT_SPEED; r.power = size; r.n = n; }
    }
    float height = AT_HEIGHT * strength * lerp(1.0, 1.7, rise) * keep;
    r.slope *= height;
    r.crest *= keep * strength;
    return r;
}

// Foam cover (0..1) of a swell that breaks on the reef: short pieces of the crest line, moving with it, gone a few seconds later.
float2 atBreak(float2 wp, AtollSwell s, float weight) {
    if (weight * s.power <= 0.02) return float2(0.0);
    float piece = smoothstep(0.44, 0.66, gs_noise2(wp / 128.0 + s.n * float2(5.3, 23.7)));
    float ragged = 0.55 * gs_noise2(wp / 31.0 + s.n * 3.1);
    float t = max(s.since - ragged, 0.0) + (s.since < ragged ? 0.9 * (ragged - s.since) : 0.0);
    float b = weight * piece * saturate(1.6 * s.power);
    float fresh = b * exp(-1.9 * t);
    return float2(max(fresh, 0.75 * b * exp(-0.62 * t)), fresh);
}

// Where the view ray meets the shallow floor: a small shift away from the camera, bent by the ripples where a pixel can still show them.
float2 atRefract(float2 wp, float3 toEye, float2 slope, float footprint) {
    return wp - toEye.xy / max(toEye.z, 0.35) * 5.0 + slope * (26.0 * (1.0 - smoothstep(2.0, 9.0, footprint)));
}
// The bottom that shows through the lagoon. The map's own sea bed is a flat floor 150 wu down there, so the lagoon floor is made up: sand a few
// metres down with coral patches, higher and rougher toward the reef. depth: its depth (wu). rgb: its colour.
float4 atFloor(float2 wp, AtollPlace a, float footprint) {
    float big = gs_noise2(wp / 620.0 + 5.1), mid = gs_noise2(wp / 170.0 + 17.0);
    float fine = lerp(gs_noise2(wp / 47.0 + 3.0), 0.5, smoothstep(12.0, 40.0, footprint));
    float grain = lerp(gs_noise2(wp / 13.0 + 9.0), 0.5, smoothstep(3.0, 11.0, footprint));
    float depth = lerp(22.0, 9.0, big) + 5.0 * (mid - 0.5);
    float heads = 0.50 * mid + 0.32 * fine + 0.18 * grain;
    float cut = lerp(0.66, 0.50, smoothstep(0.35, 0.75, big));          // patches gather in some parts, others are bare sand
    float coral = smoothstep(cut, cut + 0.09, heads);
    float flatTop = a.reef;                                             // the reef crest itself: shallow, brown and green
    depth = lerp(depth - 4.0 * coral, 3.5, 0.85 * flatTop);
    coral = max(coral, flatTop * smoothstep(0.38, 0.56, heads));
    float3 sand = float3(0.74, 0.70, 0.56) * (0.90 + 0.2 * mid);
    float3 rock = lerp(float3(0.10, 0.105, 0.060), float3(0.20, 0.155, 0.085), fine);
    return float4(lerp(sand, rock, 0.88 * coral), max(depth, 2.0));
}
static const float3 AT_K     = float3(0.078, 0.0165, 0.0125);   // absorption of clear tropical water per wu: red goes first, blue last
static const float3 AT_DEEP  = float3(0.006, 0.060, 0.125);     // light scattered back by the open sea
static const float3 AT_SHELF = float3(0.030, 0.235, 0.240);     // and over the shelf and the lagoon
#endif
