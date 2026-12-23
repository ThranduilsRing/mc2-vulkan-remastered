// WATER-ATOLL: the waves of the atoll sea and the white water they leave where the bottom rises. World position and the shader clock only.
// tests/unit/test_shore_surf.cpp compiles this file and checks that neither jumps when a crest passes or leaves the window.
// Needs gs_noise2 / gs_hash (terrain/water_reactive.slang).
#ifndef MC2_WATER_ATOLL_SWELL_SLANG
#define MC2_WATER_ATOLL_SWELL_SLANG
#include "water_atoll_field.slang"

// True scale: 1 wu = 0.2 m, a mech is 60 wu tall. The largest wave is 5 wu (1.0 m) high and 7 wu (1.4 m) where it breaks; the next one follows
// 105 to 195 wu (21 to 39 m) behind it, at the speed of a real wave of that length.
static const float AT_GAP    = 150.0;    // mean distance between two crests (wu); they sit unevenly in it
static const float AT_UNEVEN = 0.30;     // by this share of the gap
static const float AT_AHEAD  = 50.0;     // how far a crest reaches ahead (at most (0.5 - AT_UNEVEN / 2) * AT_GAP)
static const float AT_BEHIND = 200.0;    // and behind (at most (1.5 - AT_UNEVEN / 2) * AT_GAP)
static const float AT_SPEED  = 34.0;     // wu/s: a deep-water wave of that length
static const float AT_FRONT  = 9.0;      // widths (wu): steep face ahead of the crest,
static const float AT_BACK   = 20.0;     // long back behind it
static const float AT_HEIGHT = 7.0;      // crest height (wu); the rounded top reaches 0.71 of it
static const float AT_RISE   = 1.4;      // times this over the reef and the outer shallows
static const float AT_FOAM   = 2.6;      // seconds until the lace behind a crest is gone
static const float AT_LIP    = 5.0;      // the foam tumbles down the face: it starts this far ahead of the crest line
// Two trains cross at 33 degrees, so the crests are short and never stand in rows: the main one, and a smaller one 0.7 times as long.
static const float2 AT_MAIN = float2(0.5063, 0.8624), AT_SIDE = float2(-0.0491, 0.9988);
static const float AT_SMALL = 0.70, AT_SMALL_SPEED = 28.0, AT_SMALL_HEIGHT = 0.42;

// Smooth 0..1 fields for wide shapes only: bent sines, a third of the cost of gs_noise2. p in bumps, like its cells.
float atSoft(float2 p) {
    return 0.5 + 0.21 * (sin(2.3 * p.x + 1.9 * sin(1.7 * p.y + 0.6)) + sin(2.1 * p.y + 1.9 * sin(1.9 * p.x + 2.1)));
}
float atAlong(float s, float own) { return 0.5 + 0.23 * (sin(2.3 * s + own) + sin(1.37 * s + 1.7 * own + 1.0)); }   // along a crest; own = its random offset

struct AtollCrest {     // one crest at this place
    float own;          // its random number
    float height;       // 0..1 of the surface here
    float lean;         // slope of that height along the travel direction (1/wu)
    float since;        // seconds since its foaming face arrived; 1e3 = still to come
    float power;        // 0..1 its size here once it has passed, else 0
};
struct AtollSwell {
    float2 slope;       // surface slope of the waves
    float crest;        // 0..1 height of the crest at this pixel, strength included
    AtollCrest a, b;    // the crests of the main train in reach
};
// Crest n of a train, which stands d0 wu away (> 0: still to come). It is bent its own way, has its own size and its own pieces along the crest line.
// long_: length scale of the train (1 = the main one).
AtollCrest atCrest(float across, float n, float d0, float strength, float shoal, float long_, float speed) {
    AtollCrest c; c.own = 0.0; c.height = 0.0; c.lean = 0.0; c.since = 1e3; c.power = 0.0;
    if (d0 > AT_AHEAD * long_ || d0 < -AT_BEHIND * long_) return c;   // nothing of it reaches here: see the fades below
    c.own = 40.0 * gs_hash(float2(n, 31.0 + 17.0 * long_));
    float d = d0 + 26.0 * long_ * (atAlong(across / (105.0 * long_), c.own) - 0.5);
    float size = lerp(0.35, 1.0, smoothstep(0.25, 0.95, gs_hash(float2(n, 23.0 + 17.0 * long_))));
    size *= strength * lerp(0.03, 1.0, smoothstep(0.42, 0.78, atAlong(across / (105.0 * long_), 2.3 * c.own)));
    // A sharp crest with a steep face ahead and a longer back, flat in between.
    float w = (d > 0.0 ? AT_FRONT : AT_BACK) * long_ * shoal, q = sqrt(d * d / (w * w) + 0.05);
    c.height = size * exp(-1.5 * q) * (1.0 - smoothstep(20.0 * long_, 37.0 * long_, d)) * (1.0 - smoothstep(100.0 * long_, 185.0 * long_, -d));
    c.lean = -1.5 * d / (w * w * q) * c.height;
    if (d <= AT_LIP) { c.since = (AT_LIP - d) / speed; c.power = size; }
    return c;
}
// The two crests of a train in reach. The crests sit at uneven places in their gaps, so there are never two alike in a row.
void atTrain(float2 wp, float2 dir, float bend, float time, float strength, float shoal, float long_, float speed, out AtollCrest a, out AtollCrest b) {
    float across = dot(wp, float2(-dir.y, dir.x)), gap = AT_GAP * long_;
    float x = (dot(wp, dir) + bend - time * speed) / gap, cell = floor(x);
    float at0 = cell + 0.5 + AT_UNEVEN * (gs_hash(float2(cell, 11.0)) - 0.5), at1 = cell + 1.5 + AT_UNEVEN * (gs_hash(float2(cell + 1.0, 11.0)) - 0.5);
    a = atCrest(across, cell, (x - at0) * gap, strength, shoal, long_, speed);
    b = atCrest(across, cell + 1.0, (x - at1) * gap, strength, shoal, long_, speed);
}
// rise: extra height where the bottom comes up.
AtollSwell atSwell(float2 wp, float time, float strength, float rise, float footprint) {
    AtollSwell r;
    float bend = 340.0 * (atSoft(wp / 1500.0 + 2.3) - 0.5) + 70.0 * (atSoft(float2(0.8 * wp.x - 0.6 * wp.y, 0.6 * wp.x + 0.8 * wp.y) / 470.0 + 8.1) - 0.5);
    strength *= lerp(0.20, 1.0, smoothstep(0.30, 0.70, atSoft((wp - AT_DIR * (14.0 * time)) / 520.0 + 3.3)));   // calmer and livelier patches drift by
    float shoal = lerp(1.0, 0.8, rise);        // over the reef: shorter and higher
    AtollCrest c, d;
    atTrain(wp, AT_MAIN, bend, time, strength, shoal, 1.0, AT_SPEED, r.a, r.b);
    atTrain(wp, AT_SIDE, bend, time, AT_SMALL_HEIGHT * strength, shoal, AT_SMALL, AT_SMALL_SPEED, c, d);
    float keep = 1.0 - smoothstep(2.0, 14.0, footprint);
    r.slope = (AT_MAIN * (r.a.lean + r.b.lean) + AT_SIDE * (c.lean + d.lean)) * (AT_HEIGHT * lerp(1.0, AT_RISE, rise) * keep);
    r.crest = (r.a.height + r.b.height + c.height + d.height) * keep;
    return r;
}

// Foam of one crest that breaks here: a thin white line along it in short pieces, and a little lace behind it, gone after AT_FOAM seconds.
// weight: how surely a wave breaks here (the bottom rises); sea: how readily the largest crests spill far out.
float atBreaks(float across, float along, AtollCrest c, float weight, float sea) {
    if (c.power <= 0.0 || c.since <= 0.0 || c.since >= AT_FOAM + 0.3) return 0.0;
    // Pieces of 80 to 300 wu that live for about the time the crest needs for 100 wu.
    float piece = atSoft(float2(across / 150.0 + c.own, along / 105.0 + 1.7 * c.own));
    float b = weight * smoothstep(0.55 - 0.14 * weight, 0.71 - 0.14 * weight, piece) * smoothstep(0.08, 0.40, c.power);
    return max(b, sea * smoothstep(0.78, 0.87, piece) * smoothstep(0.72, 0.95, c.power));
}
float2 atFoam(float b, float t) {   // b: strength, t: seconds since the foam reached this place. x = cover, y = the fresh part
    b *= smoothstep(0.0, 0.10, t) * (1.0 - smoothstep(0.4 * AT_FOAM, AT_FOAM, t));
    float fresh = b * exp(-4.6 * max(t - 0.18, 0.0));
    return float2(max(fresh, 0.30 * b * exp(-0.8 * max(t, 0.0))), fresh);
}
float2 atBreak(float2 wp, float time, AtollSwell s, float weight, float sea) {
    if (weight <= 0.0 && sea <= 0.0) return float2(0.0, 0.0);
    float across = dot(wp, float2(-AT_MAIN.y, AT_MAIN.x)), along = dot(wp, AT_MAIN);
    float ba = atBreaks(across, along, s.a, weight, sea), bb = atBreaks(across, along, s.b, weight, sea);
    if (max(ba, bb) <= 0.0) return float2(0.0, 0.0);
    float ragged = 0.34 * gs_noise2(wp / 13.0);     // seconds the crest runs late here; the lace pattern tears the edge finer
    float2 a = atFoam(ba, s.a.since - ragged), b = atFoam(bb, s.b.since - ragged);
    // The faintest lace would show a thread here and there but cost its two texture reads all over: it ends at 0.05, without a step.
    return float2(max(max(a.x, b.x) - 0.05, 0.0) / 0.95, max(a.y, b.y));
}
#endif
