// WATER-ATOLL: the long swell of the atoll sea and the white water it leaves on the reef. World position and the shader clock only.
// tests/unit/test_shore_surf.cpp compiles this file and checks that neither jumps when a crest passes or leaves the window.
// Needs gs_noise2 / gs_hash (terrain/water_reactive.slang).
#ifndef MC2_WATER_ATOLL_SWELL_SLANG
#define MC2_WATER_ATOLL_SWELL_SLANG
#include "water_atoll_field.slang"

static const float AT_GAP    = 760.0;    // mean distance between two swells (wu); the crests sit unevenly in it
static const float AT_SPEED  = 62.0;     // wu/s: a deep-water wave of that length
static const float AT_FRONT  = 74.0;     // widths (wu): steep face ahead of the crest,
static const float AT_BACK   = 170.0;    // long back behind it
static const float AT_HEIGHT = 30.0;     // crest height (wu) at strength 1

// Smooth 0..1 fields for wide shapes only: bent sines, a third of the cost of gs_noise2. p in bumps, like its cells.
float atSoft(float2 p) {
    return 0.5 + 0.21 * (sin(2.3 * p.x + 1.9 * sin(1.7 * p.y + 0.6)) + sin(2.1 * p.y + 1.9 * sin(1.9 * p.x + 2.1)));
}
float atAlong(float s, float n) { return 0.5 + 0.23 * (sin(2.3 * s + 5.1 * n) + sin(1.37 * s + 11.7 * n + 1.0)); }   // along crest n

struct AtollCrest {     // one crest at this place
    float n;            // its number
    float height;       // 0..1 of the surface here
    float lean;         // slope of that height along the travel direction (1/wu)
    float since;        // seconds since it passed; 1e3 = still to come
    float power;        // 0..1 its size here once it has passed, else 0
};
struct AtollSwell {
    float2 slope;       // surface slope of the swell
    float crest;        // 0..1 height of the crest at this pixel, strength included
    AtollCrest a, b;    // the crests of the two gaps in reach
};
// Crest n, which stands d0 wu away (> 0: still to come). It is bent its own way, has its own size and its own stretch along the crest line.
AtollCrest atCrest(float across, float n, float d0, float strength, float shoal) {
    AtollCrest c; c.n = n; c.height = 0.0; c.lean = 0.0; c.since = 1e3; c.power = 0.0;
    if (d0 > 170.0 || d0 < -620.0) return c;    // nothing of it reaches here: see the fades below
    float d = d0 + 120.0 * (atAlong(across / 700.0, n) - 0.5);
    float size = lerp(0.35, 1.0,smoothstep(0.62 - 0.32 * strength, 0.95 - 0.32 * strength, gs_hash(float2(n, 23.0))));
    size *= smoothstep(0.26, 0.60, atAlong(across / 980.0, n + 0.4));
    // A sharp crest with a dark face ahead and a lighter back, flat in between, as steep swell has.
    float w = (d > 0.0 ? AT_FRONT : AT_BACK) * shoal, q = sqrt(d * d / (w * w) + 0.05);
    c.height = size * exp(-1.5 * q) * (1.0 - smoothstep(60.0, 105.0, d)) * (1.0 - smoothstep(420.0, 540.0, -d));
    c.lean = -1.5 * d / (w * w * q) * c.height;
    if (d <= 0.0) { c.since = -d / AT_SPEED; c.power = size; }
    return c;
}
// The crests sit at uneven places in their gaps, so there are never two alike in a row. rise: extra height over the reef.
AtollSwell atSwell(float2 wp, float time, float strength, float rise, float footprint) {
    AtollSwell r;
    float across = dot(wp, float2(-AT_DIR.y, AT_DIR.x));
    float along = dot(wp, AT_DIR) + 200.0 * (atSoft(wp / 1500.0 + 2.3) - 0.5);
    float x = along / AT_GAP - time * (AT_SPEED / AT_GAP), cell = floor(x);
    float shoal = lerp(1.0, 0.72, rise);        // over the reef: shorter and higher
    float at0 = cell + 0.5 + 0.56 * (gs_hash(float2(cell, 11.0)) - 0.5), at1 = cell + 1.5 + 0.56 * (gs_hash(float2(cell + 1.0, 11.0)) - 0.5);
    r.a = atCrest(across, cell, (x - at0) * AT_GAP, strength, shoal);
    r.b = atCrest(across, cell + 1.0, (x - at1) * AT_GAP, strength, shoal);
    float keep = strength * (1.0 - smoothstep(14.0, 46.0, footprint));
    r.slope = AT_DIR * ((r.a.lean + r.b.lean) * AT_HEIGHT * lerp(1.0, 1.7, rise) * keep);
    r.crest = (r.a.height + r.b.height) * keep;
    return r;
}

// Foam of one crest that breaks here: a white line along it, broken into pieces, and the lace it leaves behind for some seconds.
// x = cover, y = the fresh part. sea: how readily the largest crests spill far out, where there is no reef.
float2 atBreakOne(float2 wp, float across, float along, AtollCrest c, float ragged, float weight, float sea) {
    float t = c.since - ragged;
    if (c.power <= 0.0 || t <= 0.0 || t >= 8.5) return float2(0.0, 0.0);
    float spill = sea * smoothstep(0.55, 0.95, c.power);
    if (spill > weight) spill *= smoothstep(0.44, 0.62,gs_noise2(wp / 520.0 + 9.0 * c.n));
    float b = max(weight, spill);
    if (b <= 0.0) return float2(0.0, 0.0);
    b *= smoothstep(0.30, 0.50, gs_noise2(float2(across / 230.0 + 5.3 * c.n, along / 900.0 + 23.7 * c.n))) * saturate(1.8 * c.power) * smoothstep(0.0, 0.10, t);
    float fresh = b * exp(-1.6 * max(t - 0.25, 0.0)) * (1.0 - smoothstep(4.0, 8.5, t));
    return float2(max(fresh, 0.55 * b * exp(-0.22 * t) * (1.0 - smoothstep(4.0, 8.5, t))), fresh);
}
float2 atBreak(float2 wp, float time, AtollSwell s, float weight, float sea) {
    if (weight <= 0.0 && sea * max(s.a.power, s.b.power) <= 0.0) return float2(0.0, 0.0);
    float across = dot(wp, float2(-AT_DIR.y, AT_DIR.x)), along = dot(wp, AT_DIR);
    float ragged = 0.42 * gs_noise2(wp / 34.0) + 0.16 * gs_noise2(wp / 11.0);     // seconds the crest runs late here
    float2 a = atBreakOne(wp, across, along, s.a, ragged, weight, sea), b = atBreakOne(wp, across, along, s.b, ragged, weight, sea);
    // Between two swells small waves keep the reef edge awake: short thin lines, each with its own place along the reef.
    float small = 0.0;
    if (weight > 0.0) {
        float u = along / 105.0 + 0.35 * gs_noise2(wp / 160.0 + 5.5) - 0.33 * time - 0.3 * ragged, k = floor(u), f = u - k;
        small = 0.75 * weight * smoothstep(0.62, 0.78, gs_noise2(float2(across / 145.0 + 7.1 * k, 3.3 * k))) * smoothstep(0.55, 0.90, f) * (1.0 - smoothstep(0.93, 1.0, f));
    }
    return float2(max(small, max(a.x, b.x)), max(0.8 * small, max(a.y, b.y)));
}
#endif
