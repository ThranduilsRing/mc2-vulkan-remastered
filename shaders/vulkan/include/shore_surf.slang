// WATER-SHORE-REDO (MC2_WATER_SHORE_VARIETY 5): one wave field shared by the water surface (water_geom.frag) and the beach and cliffs
// (terrain_tier1.frag, terrain_tier1_baked.frag). Every value is a pure function of world position and the shader clock: no history, no
// screen input, so nothing ghosts or crawls when the camera moves.
//
// No wave here takes its phase from the distance to the shore or from the depth (owner 11-27 .. 12-22: lines parallel to every shore, rings
// round every deep spot). The phase comes from a soft, wide picture of the coast baked at map load (RenderCore/surf_shore.h: waves turn toward
// the beach, no crest repeats the shoreline); without it, from the open-water swell. Depth only decides WHERE a wave may break and how
// strongly. scripts/tests/test_water_no_shore_phase.py fails when a phase from shore distance or depth comes back.
//   arrive : one swell, the period and length of the open water's (gsElevation's train `a`), timed by the baked coast (ssShore).
//   break  : each wave n breaks at its own depth, drawn from noise over the coast and the wave number: an irregular line, never a contour.
//   run up : the bore of wave n climbs the sand to its own height and drains back; the sand stays dark until it dries.
//   rock   : no run-up and almost no foam, a thin wet line and a pale washed band above it.
// Needs gs_noise2 (terrain/water_reactive.slang).
#ifndef MC2_SHORE_SURF_SLANG
#define MC2_SHORE_SURF_SLANG

static const float SS_SCALE     = 14.0;     // world units per study unit: equal to kSwellScale in water_geom.frag
static const float SS_CLOCK     = 0.95;     // swell clock: a wave every 7.3 s (the study swell at 0.4 took 17.3 s, too slow for surf)
static const float SS_K0        = 0.0552;   // main swell wavenumber (1/wu), 114 wu long
static const float SS_REACH_WU  = 110.0;    // breakers live this close to a sandy shore
static const float SS_BREAK_WU  = 7.5;      // mean depth (wu) where a wave starts to break
static const float SS_RUNUP_WU  = 4.4;      // highest run-up above the still water (wu)
static const float SS_TWO_PI    = 6.2831853;

// 1091 (owner 12-22): waves and foam only on the open sea. 0 still water (lakes, rivers) .. 1 open sea at wp: the per-vertex field of
// RenderCore/open_water.h, stored after the map heights in the height buffer; the including shader names that buffer SS_OPEN_SEA_PLANE.
// Exactly 1 between four vertices of 1 (a + (b - a) * t), so the open coast keeps every pixel. 1 when the buffer has no such plane.
// Map vertex coordinates of wp, clamped to the grid. Vertex (i, j) is at (i * 128 - halfMap, halfMap - j * 128), halfMap = side * 64
// (gos_terrain_lod_chunk_upload.cpp, terrain_tier1.vert.slang): one vertex per 128 wu, not side - 1 steps across 2 * halfMap.
float2 ssOpenSeaGrid(float2 wp, int side, float halfMap) {
    return float2(min(max((wp.x + halfMap) / 128.0, 0.0), float(side - 1)), min(max((halfMap - wp.y) / 128.0, 0.0), float(side - 1)));
}
#ifdef SS_OPEN_SEA_PLANE
float ssOpenSea(float2 wp, int side, float halfMap) {
    uint count, stride;
    SS_OPEN_SEA_PLANE.GetDimensions(count, stride);
    const uint plane = uint(max(side, 0) * max(side, 0));
    if (side < 2 || count < 2u * plane) return 1.0;
    float2 g = ssOpenSeaGrid(wp, side, halfMap);
    int2 i0 = min(int2(floor(g)), int2(side - 2));
    float2 f = g - float2(i0);
    int at = int(plane) + i0.x + i0.y * side;
    float a = SS_OPEN_SEA_PLANE[at], b = SS_OPEN_SEA_PLANE[at + 1], c = SS_OPEN_SEA_PLANE[at + side], d = SS_OPEN_SEA_PLANE[at + side + 1];
    float top = a + (b - a) * f.x, bottom = c + (d - c) * f.x;
    return top + (bottom - top) * f.y;
}
#endif

struct SurfWave {
    float n;        // index of the last wave whose crest passed this point
    float u;        // 0..1: time since that crest passed, in wave periods
    float2 dir;     // where the wave runs: toward the beach
    float expo;     // 0 lee coast .. 1 the open swell runs straight at the coast
    float climb;    // height (wu) the water needs on top of the ground's own before it can get here (RenderCore/surf_shore.h)
};

// Travel direction of the main swell out at sea (the gradient of its phase).
float2 ssSwellDir(float2 wp) {
    float2 p = wp / SS_SCALE;
    float c = cos(0.19 * p.y - 0.23 * p.x);
    return normalize(float2(0.28 - 0.0736 * c, 0.72 + 0.0608 * c));
}
#ifdef SS_SHORE_PLANE
// The coast as the surf feels it (RenderCore/surf_shore.h): x = arrival of the swell in wave periods, yz = way to the land, w = climb. Four floats per
// vertex of the fine height grid, behind the planes of the terrain's height buffer. A wide, soft picture of the coast, baked at map load.
float4 ssShore(float2 wp) {
    const int side = SS_SHORE_SIDE;
    float2 g = float2(min(max((wp.x + SS_SHORE_HALF) / 32.0, 0.0), float(side - 1)), min(max((SS_SHORE_HALF - wp.y) / 32.0, 0.0), float(side - 1)));
    int2 c = min(int2(floor(g)), int2(side - 2));
    float2 f = g - float2(float(c.x), float(c.y));
    const int at = 5 * side * side + (side + 2) * (side + 2) + 4 * (c.x + c.y * side), row = 4 * side;
    #define SS_AT(k) float4(SS_SHORE_PLANE[k], SS_SHORE_PLANE[(k) + 1], SS_SHORE_PLANE[(k) + 2], SS_SHORE_PLANE[(k) + 3])
    return lerp(lerp(SS_AT(at), SS_AT(at + 4), f.x), lerp(SS_AT(at + row), SS_AT(at + row + 4), f.x), f.y);
}
#endif
// toShore: unit vector to the beach; coast: 0 where the seabed has no real slope. Both only for a map without the baked coast.
SurfWave ssWave(float2 wp, float2 toShore, float coast, float time) {
    SurfWave w;
    float t = time * SS_CLOCK + 7.38;
    float2 p = wp / SS_SCALE;
    float a = 0.72 * p.y + 0.28 * p.x + 0.32 * sin(0.19 * p.y - 0.23 * p.x);
    w.dir = ssSwellDir(wp); w.climb = 0.0;
    float2 land = toShore;
#ifdef SS_SHORE_PLANE
    if (SS_SHORE_ON) {
        const float4 shore = ssShore(wp);
        a = SS_TWO_PI * shore.x; w.climb = shore.w;
        const float clear = length(float2(shore.y, shore.z));
        land = float2(shore.y, shore.z) / max(clear, 1e-4);
        coast = smoothstep(0.08, 0.30, clear);   // not the slope of the bed at this pixel: sea and sand see different ones, and the foam broke off where they met
    }
#endif
    w.expo = smoothstep(-0.55, 0.45, dot(w.dir, land)) * coast;   // the swell wraps round a coast; only the true lee side is calm
#ifdef SS_SHORE_PLANE
    if (SS_SHORE_ON) w.dir = land;
#endif
    // The crest line is ragged: a slow meander and a small tear, both fixed to the seabed.
    float ragged = 1.5 * (gs_noise2(wp / 260.0 + 3.1) - 0.5) + 0.55 * (gs_noise2(wp / 52.0 + 17.0) - 0.5) + 0.25 * (gs_noise2(wp / 17.0 + 7.0) - 0.5);
    float psi = -(a - 0.91 * t + ragged) / SS_TWO_PI;
    w.n = floor(psi); w.u = psi - w.n;
    return w;
}
float ssSetHeight(float n) { return 0.62 + 0.76 * gs_hash(float2(n, 5.0)); }   // sets: some waves are bigger than others

// 0..1: how much of the surf there can be at depth h (wu), d wu from the shore. 0 from 16 wu depth and from SS_REACH_WU on, where the caller stops.
float ssSurfZone(float h, float d) { return (1.0 - smoothstep(11.0, 16.0, h)) * (1.0 - smoothstep(0.7 * SS_REACH_WU, SS_REACH_WU, d)); }

// One draw per wave and piece of coast, 0..1: how strongly wave n breaks there AND how far its water climbs the sand.
float ssSize(float2 p, float n) { return smoothstep(0.20, 0.72, gs_noise2(p / 210.0 + n * float2(5.31, 11.7))); }

// Strength 0..1 of wave n breaking here. h: water depth (wu); d as above (a steep shore breaks on its face, not far offshore).
// In the last hand's breadth of water it no longer depends on either, so the sand carries on with the value the sea ends with.
float ssBreak(float2 wp, float n, float h, float d, float strength) {
    if (strength <= 0.0) return 0.0;
    float size = ssSize(wp, n);
    float hb = SS_BREAK_WU * (0.35 + 1.25 * size) * ssSetHeight(n);
    float he = min(h, 0.22 * d + 0.3);
    return (1.0 - smoothstep(0.55 * hb, 1.05 * hb, he)) * lerp(0.45, 1.0, size) * strength;   // stronger here, weaker there, but one front along the beach
}
// Highest point of wave n on the sand (wu above still water).
float ssRunTop(float2 shoreP, float n, float strength) { return SS_RUNUP_WU * (0.42 + 0.75 * ssSize(shoreP, n)) * ssSetHeight(n) * strength; }
float ssRunStrength(float expo) { return lerp(0.38, 1.0, expo); }   // the sheet also moves on a lee shore, a little
float ssRunShape(float u) {   // 0 at the still waterline, 1 at the top: quick up, slow back
    float x = u < 0.26 ? (u - 0.26) / 0.26 : (u - 0.26) / 0.62;
    return saturate(1.0 - x * x);
}

// Wave n ends at u = 1 where wave n + 1 begins at u = 0, so every value below must be the same on both sides: what the next wave brings is
// there before its crest passes, and what is left of an old wave is gone by then. tests/unit/test_shore_surf.cpp compiles this file and checks it.
float ssNext(float u) { return smoothstep(0.93, 1.0, u); }     // 0..1 over the last half second: the next wave takes over
float ssFirst(float u) { return smoothstep(0.0, 0.04, u); }    // 0..1 over the first quarter second: the new wave stands

struct SurfCrest {
    float now;      // foam cover of the wave that passed last, still to be cut by its foam pattern
    float before;   // what is left of the wave before it, in a pattern of its own
    float fresh;    // the bright part of `now`, just made
    float slope;    // surface slope toward the shore
};
// before, now, next: strengths (ssBreak) of the waves n - 1, n and n + 1 here; next counts only shortly before its crest (u > 0.8).
// front: length of the crest's front edge in wave periods; a pixel wider than a wave (76 wu and more) counts as one wave, so that the crest
// stands in full when the next one takes over.
SurfCrest ssCrest(float before, float now, float next, float u, float front) {
    SurfCrest c;
    float rise = smoothstep(0.0, min(front, 1.0), u), old = 1.0 - smoothstep(0.8, 1.0, u);
    c.fresh = now * exp(-6.0 * u) * rise * old;
    c.now = max(c.fresh, 0.75 * now * exp(-2.1 * u) * rise);
    c.before = 0.75 * before * exp(-2.1 * (1.0 + u)) * old;
    // The bore itself: a steep face ahead of the crest, a long back behind it.
    float face = smoothstep(0.86, 0.985, u) * (1.0 - smoothstep(0.985, 1.0, u));
    c.slope = 0.05 * now * exp(-5.0 * u) * ssFirst(u) * (1.0 - smoothstep(0.6, 0.8, u)) - 0.22 * max(now, next) * face;
    return c;
}

// ---- the foam itself: one function for the sea and the sand ----
// The sand draws its foam on under the last half wu of water (ssUnderSea, 1 at the waterline). The sea draws there only what is still missing, so
// the two together hide the same share of the ground at every depth: no line where one takes over.
float ssUnderSea(float depth) { return 1.0 - smoothstep(0.0, 0.5, depth); }
float ssSeaShare(float foam, float depth) { return saturate(1.0 - (1.0 - foam) / max(1.0 - foam * ssUnderSea(depth), 1e-3)); }
// The water carries its foam: up the beach with the sheet and back down with it (wu along the way the swell runs). A function of the wave and of
// the place on the coast only, so both sides of the waterline move the same pattern by the same way.
float ssRide(float runTop, float age) { return 5.0 * runTop * ssRunShape(age); }
// The share of a pixel that foam of this cover hides. Foam is a net: much of it closes the cells, little leaves thin walls with holes between them,
// and the walls stay joined while they thin. lace: how far from a wall (ssLace).
float ssTorn(float cover, float fresh, float lace, float px) {
    float c = saturate(cover), wall = lerp(0.05, 0.95, c * sqrt(c));
    float torn = (1.0 - smoothstep(0.45 * wall, wall + 0.06 + 0.10 * px, lace)) * smoothstep(0.02, 0.16, cover);
    float mean = saturate(1.1 * wall) * smoothstep(0.02, 0.16, cover);
    return 0.75 * lerp(0.72, 0.98, saturate(1.4 * fresh)) * lerp(torn, mean, smoothstep(2.5, 7.0, px));   // a wide pixel takes the mean; never pure white
}
// Distance from the nearest wall of a net of irregular cells, 0 on the wall. The cells are a little longer along dir, the pull of the water.
float ssCells(float2 p, float2 dir) {
    float2 cell = floor(p), f = p - cell;
    // Only the 3 x 3 cells round the place are looked at. A point outside them is at least 1.2 * sqrt(1 - 0.3) - 0.3 = 0.70 away, so what is farther
    // counts as 0.70: no edge where the cell under the place changes.
    float a = 0.70, b = 0.70;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float2 o = float2(float(x), float(y));
            float2 r = o - f + 0.2 + 0.6 * float2(gs_hash(cell + o), gs_hash(cell + o + float2(17.3, 41.7)));
            float along = dot(r, dir), d = sqrt(max(dot(r, r) - 0.3 * along * along, 0.0)) - 0.3 * gs_hash(cell + o + float2(5.7, 90.1));   // big holes next to small ones
            if (d < a) { b = a; a = d; } else if (d < b) b = d;
        }
    return b - a;
}
#ifdef SS_FOAM_TEX
static const float SS_CELL_WU = 8.5;   // 1.7 m: the big holes of the net; the small ones are 0.7 m
float ssLace(float2 wp, float2 dir, float n, float ride, float2 dx, float2 dy) {
    float2 p = wp - dir * ride + gs_hash(float2(n, 3.0)) * float2(826.0, 354.0) + gs_hash(float2(n, 9.0)) * float2(-236.0, 590.0);   // every wave tears it anew
    float froth = SS_FOAM_TEX.SampleGrad(frac(p / 61.0), dx / 61.0, dy / 61.0).r;
    float thin = gs_noise2(p / 31.0 + 3.0) + 0.5 * gs_noise2(p / 11.0 + 9.0);   // 0 .. 1.5: here the foam holds together, there it has gone
    p += 7.0 * float2(gs_noise2(p / 9.0), gs_noise2(p / 9.0 + 31.0)) + 2.2 * float2(gs_noise2(p / 3.1 + 5.0), gs_noise2(p / 3.1 + 47.0));   // no two cells alike
    return max(min(ssCells(p / SS_CELL_WU, dir), 0.16 + ssCells(p / 3.7 + 7.7, dir)) + 0.40 * (0.3 - froth) + 0.45 * (thin - 0.62), 0.0);
}
float ssFoam(float2 wp, SurfWave w, SurfCrest c, float2 dx, float2 dy, float px) {
    float foam = 0.0, run = ssRunStrength(w.expo);
    if (c.now > 0.01) foam = ssTorn(c.now, c.fresh, ssLace(wp, w.dir, w.n, ssRide(ssRunTop(wp, w.n, run), w.u), dx, dy), px);
    if (c.before > 0.01) foam = max(foam, ssTorn(c.before, 0.0, ssLace(wp, w.dir, w.n - 1.0, ssRide(ssRunTop(wp, w.n - 1.0, run), 1.0 + w.u), dx, dy), px));
    return foam;
}
#endif

// Foam cover of a rock standing in the water. delta: from its centre. The swell heaps up on the side it comes from, white water rings the
// stone and a thin tail of lace drifts off its lee. Nothing of it is left at ssRockReach from the stone, however wide the pixel.
#include "../../include/water_rock_reach.hglsl"
float ssRockFade(float off, float radius) { return 1.0 - smoothstep(0.75, 1.0, off / ssRockReach(radius)); }
float ssRock(float2 wp, float2 delta, float radius, float seed, SurfWave w, float footprint) {
    float dist = max(length(delta), 0.01), off = dist - radius, next = ssNext(w.u);
    float windward = 0.5 - 0.5 * dot(delta / dist, w.dir);
    float size = saturate(radius / 9.0);
    float torn = gs_noise2(wp / 5.3 + seed + w.n * 3.7);
    if (next > 0.0) torn = lerp(torn, gs_noise2(wp / 5.3 + seed + (w.n + 1.0) * 3.7), next);
    float rag = 0.55 + 0.9 * torn;
    float hit = exp(-4.5 * w.u) * lerp(0.511109, 1.0, ssFirst(w.u)) + 0.5 * next;   // 0.511109 = its value at u = 1
    float width = (1.2 + size * (2.2 + 6.5 * hit * windward)) * rag + footprint;
    float ring = 1.0 - smoothstep(0.35 * width, 1.5 * width, max(off, 0.0));
    float side = dot(delta, float2(-w.dir.y, w.dir.x)), along = dot(delta, w.dir);
    float lane = max(0.75 * radius + 0.12 * max(along, 0.0) + 2.0 * (gs_noise2(wp / 11.0 + 3.0) - 0.5), 0.1);   // a lane of width 0 turned the whole lee white
    float tail = smoothstep(0.0, radius, along) * (1.0 - smoothstep(0.55 * lane, 1.1 * lane, abs(side))) * exp(-max(off, 0.0) / (1.2 * radius + 4.0));
    return max(ring * (0.16 + 0.45 * hit * windward), 0.16 * tail * (0.6 + 0.4 * lerp(exp(-2.0 * w.u), 1.0, next))) * ssRockFade(off, radius);
}

// ---- beach ----
struct SurfSand {
    float film;     // 1 where the running sheet of water covers the sand now
    float wet;      // 1 = just wetted .. 0 = dry
};
// How much of a wave's foam there is at height z of the beach: all of it at the waterline and on the sheet, which carries it up; where the sheet has
// run back off the sand it stays behind and dissolves. top: the wave's run-up; age: wave periods since its crest, 0..2; e: soft edge.
float ssCarried(float z, float top, float age, float e) {
    float front = top * ssRunShape(age);
    float sheet = 1.0 - smoothstep(front - e, front + e, z);
    float bare = max(age - 0.26 - 0.62 * sqrt(saturate(1.0 - z / max(top, 0.01))), 0.0);   // since the sheet left this height
    float left = exp(-5.0 * bare) * smoothstep(0.24, 0.27, age) * (1.0 - smoothstep(top - e, top + e, z));
    return lerp(1.0, max(sheet, left) * lerp(1.0, 0.7, saturate(z / max(top, 0.01))), smoothstep(0.0, 0.5, z));
}
// The leading edge: where the sheet ends, its froth is densest, and it thins toward the sea. z: height above still water, below 0 in the sea, so the
// edge is one thing on both sides of the waterline. now: strength of wave w.n here, top0 and top1: its run-up and that of the wave before.
SurfCrest ssFront(SurfCrest c, SurfWave w, float now, float z, float top0, float top1, float e) {
    float front = top0 * ssRunShape(w.u), carried = ssCarried(z, top0, w.u, e);
    float hold = smoothstep(0.0, 0.08, w.u) * (1.0 - 0.45 * smoothstep(0.30, 0.70, w.u)) * (1.0 - smoothstep(0.72, 0.97, w.u));
    float behind = max(front - z, 0.0), here = 1.0 - smoothstep(front - e, front + e, z);
    float lip = saturate(2.2 * now) * hold * here * (0.62 * exp(-behind / 0.35) + 0.38 * exp(-behind / 1.6));
    c.now = max(c.now * carried, lip); c.fresh = max(c.fresh * carried, 0.7 * lip);
    c.before *= ssCarried(z, top1, 1.0 + w.u, e);
    return c;
}
SurfCrest ssSeaFront(SurfCrest c, float2 wp, SurfWave w, float h, float d, float strength) {   // the same edge seen from the water, h deep, d from the shore
    float run = ssRunStrength(w.expo);
    return ssFront(c, w, ssBreak(wp, w.n, h, d, strength), w.climb - h, ssRunTop(wp, w.n, run), ssRunTop(wp, w.n - 1.0, run), 0.10);
}
// z: height of the sand above still water. jitter: small ragged height offset. soft: height one pixel spans.
SurfSand ssSand(float2 shoreP, SurfWave w, float z, float jitter, float soft) {
    SurfSand s;
    float strength = ssRunStrength(w.expo);
    float zj = z + jitter;
    float top0 = ssRunTop(shoreP, w.n, strength), top1 = ssRunTop(shoreP, w.n - 1.0, strength), top2 = ssRunTop(shoreP, w.n - 2.0, strength);
    float front = max(top0 * ssRunShape(w.u), 0.25);   // the last hand's breadth is always awash: the still waterline itself never shows
    float e = 0.10 + soft;
    s.film = 1.0 - smoothstep(front - e, front + e, zj);
    // Wet up to the highest point of this wave so far, drying over the next two.
    float peak = w.u < 0.26 ? front : max(top0, 0.25);
    const float k = 0.75;   // wide edges: the marks of the older waves melt into one soft wet slope, no lines along the shore
    float w0 = 1.0 - smoothstep(peak - 1.3, peak + k, zj);
    float w1 = (1.0 - smoothstep(top1 - 1.3,top1 + k + 0.2 * ssNext(w.u), zj)) * (1.0 - 0.42 * w.u);
    float w2 = (1.0 - smoothstep(top2 - 1.3,top2 + k + 0.2, zj)) * (0.58 - 0.30 * w.u);
    float damp = 0.28 * (1.0 - smoothstep(0.55 * SS_RUNUP_WU, 1.25 * SS_RUNUP_WU, zj));
    w2 = lerp(w2, min(w2, damp), smoothstep(0.8, 1.0, w.u));   // the oldest mark has melted into the damp sand when the next wave comes
    s.wet = max(max(w0, w1), max(w2, damp));
    return s;
}
// ---- ground pixel (terrain shaders) ----
struct SurfGround { float wet, gloss, film, pale; };
// z: ground height above still water; downhill: unit vector to the water; tanS: tangent of the wide slope; px: world width of a pixel.
// open: ssOpenSea. Every mark of the waves is times open; still water (open 0) leaves only a thin damp line, and none of the wave work runs.
// Rock gets no run-up: a thin dark wet line at the water and above it a band the sea has washed pale.
// No value may end at a height: an edge there is a contour line along the shore (owner 12-22: never again). So the two ranges below reach past
// everything the sea can do, and what a wide pixel spreads higher than that fades out first.
static const float SS_SAND_TOP = 8.75;     // highest wet mark: 7.11 (run-up) + 0.95 (its soft edge) + 0.68 (jitter)
static const float SS_ROCK_TOP = 13.75;    // highest pale rock: 11 + 4 * 0.68
static const float SS_SEAM     = 4.0;      // depth (wu) over which the sheet of water on the sand passes into the sea, whose own colour grows with depth
SurfGround ssGround(float2 wp, float height, float2 downhill, float tanS, float px, float time, float open) {
    SurfGround g; g.wet = 0.0; g.gloss = 0.0; g.film = 0.0; g.pale = 0.0;
    float steep = smoothstep(0.30, 0.60, tanS), z = max(height, 0.0);
    if (z >= (steep > 0.0 ? SS_ROCK_TOP : SS_SAND_TOP)) return g;
    // The bed under clear water keeps more of the sand's light; the caller stops at 40 wu.
    float bed = lerp(1.0, 0.35, smoothstep(0.0, 9.0, -height)) * (1.0 - smoothstep(25.0, 40.0, -height));
    if (height <= -SS_SEAM) { g.wet = bed; return g; }
    float ragged = (gs_noise2(wp / 23.0) - 0.5) * 0.9 + (gs_noise2(wp / 7.7 + 4.0) - 0.5) * 0.45;
    if (open > 0.0 && steep > 0.0) {
        float zr = z + 4.0 * ragged * smoothstep(0.0, 2.0, z);
        g.pale = steep * smoothstep(0.6, 2.2, zr) * (1.0 - smoothstep(4.0, 11.0, zr));
        g.wet = steep * (1.0 - smoothstep(0.7, 2.0, zr));
        g.gloss = 0.5 * g.wet;
    }
    if (open > 0.0 && steep < 1.0) {
        SurfWave w = ssWave(wp, -downhill, 1.0, time);
        SurfSand s = ssSand(wp, w, z + w.climb, ragged * smoothstep(0.0, 0.8, z), px * min(tanS, 0.6));
        float sand = 1.0 - steep, low = 1.0 - smoothstep(7.0, SS_SAND_TOP, z);
        g.film = s.film * low * sand;
        g.wet = max(g.wet, s.wet * sand);
        g.gloss = max(g.gloss, saturate(max(s.film * low, (s.wet - 0.55) * 2.2)) * sand);
    }
    g.wet *= open; g.gloss *= open; g.film *= open; g.pale *= open;
    if (open < 1.0) {   // still water: the ground is damp a hand's breadth above the water, no wide wet band
        float still = (1.0 - smoothstep(0.15, 1.1, z + 0.5 * ragged * smoothstep(0.0, 0.8, z))) * (1.0 - open);
        g.wet = max(g.wet, still);
    }
    // At the still waterline both sides agree: everything there is wet, and the sheet of water goes on a little way under the sea.
    g.wet = height > 0.0 ? max(g.wet, 1.0 - smoothstep(0.0, 0.5, height)) : bed;
    float under = 1.0 - smoothstep(0.0, SS_SEAM, -height);
    g.film *= under; g.gloss *= 1.0 - smoothstep(0.0, 1.6, -height);   // the sea's own skin begins where this one ends (water_geom.frag: 0 to 1.6 wu)
    return g;
}
#ifdef SS_FOAM_TEX
// Foam of the sea on the sand, 0..1 of the pixel. The same waves, pattern and amount as in the water: at height 0 this is what water_geom.frag draws.
float ssGroundFoam(float2 wp, float height, float2 downhill, float tanS, float px, float2 dx, float2 dy, float time, float open) {
    float z = max(height, 0.0), sand = (1.0 - smoothstep(0.30, 0.60, tanS)) * open;   // still water throws no foam on its shore
    if (z >= SS_SAND_TOP || height <= -SS_SEAM || sand <= 0.0) return 0.0;
    SurfWave w = ssWave(wp, -downhill, smoothstep(0.03, 0.08, tanS), time);
    z += w.climb;
    float strength = 0.75 * sand * w.expo * (1.0 - smoothstep(7.0, SS_SAND_TOP, z)), run = ssRunStrength(w.expo);
    if (strength <= 0.0) return 0.0;
    float ragged = (gs_noise2(wp / 23.0) - 0.5) * 0.9 + (gs_noise2(wp / 7.7 + 4.0) - 0.5) * 0.45, zj = max(z + ragged * smoothstep(0.0, 0.8, height), 0.0);
    float e = 0.10 + px * min(tanS, 0.6), top0 = ssRunTop(wp, w.n, run), top1 = ssRunTop(wp, w.n - 1.0, run);
    float now = ssBreak(wp, w.n, 0.0, 0.0, strength);
    SurfCrest c = ssCrest(ssBreak(wp, w.n - 1.0, 0.0, 0.0, strength), now, 0.0, w.u, max(0.025, 1.5 * px * SS_K0 / SS_TWO_PI));
    c = ssFront(c, w, now, height > 0.0 ? zj : height + w.climb, top0, top1, e);
    return ssFoam(wp, w, c, dx, dy, px) * ssUnderSea(-height);
}
#endif
#endif
