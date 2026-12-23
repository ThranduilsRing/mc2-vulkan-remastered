// WATER-SHORE-REDO (MC2_WATER_SHORE_VARIETY 5): one wave field shared by the water surface (water_geom.frag) and the beach and cliffs
// (terrain_tier1.frag, terrain_tier1_baked.frag). Every value is a pure function of world position and the shader clock: no history, no
// screen input, so nothing ghosts or crawls when the camera moves.
//
// No wave here takes its phase from the distance to the shore or from the depth (owner 11-27 .. 12-22: lines parallel to every shore, rings
// round every deep spot). The phase is the open-water swell's own, a function of world position and time; depth only decides WHERE a wave
// may break and how strongly. scripts/tests/test_water_no_shore_phase.py fails when a phase from shore distance or depth comes back.
//   arrive : the open-water main swell (gsElevation's train `a`) is the only wave source.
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
    float2 dir;     // the open swell's travel direction
    float expo;     // 0 lee coast .. 1 the swell runs straight at the coast
};

// Travel direction of the main swell (the gradient of its phase).
float2 ssSwellDir(float2 wp) {
    float2 p = wp / SS_SCALE;
    float c = cos(0.19 * p.y - 0.23 * p.x);
    return normalize(float2(0.28 - 0.0736 * c, 0.72 + 0.0608 * c));
}
// toShore: unit vector to the beach. coast: 0 where the seabed has no real slope.
SurfWave ssWave(float2 wp, float2 toShore, float coast, float time) {
    SurfWave w;
    float t = time * SS_CLOCK + 7.38;
    float2 p = wp / SS_SCALE;
    float a = 0.72 * p.y + 0.28 * p.x - 0.91 * t + 0.32 * sin(0.19 * p.y - 0.23 * p.x);
    w.dir = ssSwellDir(wp);
    w.expo = smoothstep(-0.25, 0.7, dot(w.dir, toShore)) * coast;
    // The crest line is ragged: a slow meander and a small tear, both fixed to the seabed.
    float ragged = 1.9 * (gs_noise2(wp / 230.0 + 3.1) - 0.5) + 1.3 * (gs_noise2(wp / 52.0 + 17.0) - 0.5) + 0.55 * (gs_noise2(wp / 17.0 + 7.0) - 0.5);
    float psi = -(a + ragged) / SS_TWO_PI;
    w.n = floor(psi); w.u = psi - w.n;
    return w;
}
float ssSetHeight(float n) { return 0.62 + 0.76 * gs_hash(float2(n, 5.0)); }   // sets: some waves are bigger than others

// 0..1: how much of the surf there can be at depth h (wu), d wu from the shore. 0 from 16 wu depth and from SS_REACH_WU on, where the caller stops.
float ssSurfZone(float h, float d) { return (1.0 - smoothstep(11.0, 16.0, h)) * (1.0 - smoothstep(0.7 * SS_REACH_WU, SS_REACH_WU, d)); }

// Strength 0..1 of wave n breaking here. h: water depth (wu); d as above (a steep shore breaks on its face, not far offshore).
float ssBreak(float2 wp, float n, float h, float d, float strength) {
    if (strength <= 0.0) return 0.0;
    float r = gs_noise2(wp / 175.0 + n * float2(17.31, 9.17));
    float hb = SS_BREAK_WU * (0.35 + 1.25 * r) * ssSetHeight(n);
    float he = min(h, 0.22 * d + 0.3);
    float b = 1.0 - smoothstep(0.55 * hb, 1.05 * hb, he);
    float gap = smoothstep(0.22, 0.55, gs_noise2(wp / 62.0 + n * float2(5.3, 23.7)));   // the crest does not break along its whole length
    return b * lerp(0.18, 1.0, gap) * strength;
}

// Wave n ends at u = 1 where wave n + 1 begins at u = 0, so every value below must be the same on both sides: what the next wave brings is
// there before its crest passes, and what is left of an old wave is gone by then. tests/unit/test_shore_surf.cpp compiles this file and checks it.
float ssNext(float u) { return smoothstep(0.93, 1.0, u); }     // 0..1 over the last half second: the next wave takes over
float ssFirst(float u) { return smoothstep(0.0, 0.04, u); }    // 0..1 over the first quarter second: the new wave stands

struct SurfCrest {
    float cover;    // foam cover, still to be cut by a foam pattern
    float fresh;    // the bright part of it, just made
    float slope;    // surface slope toward the shore
};
// before, now, next: strengths (ssBreak) of the waves n - 1, n and n + 1 here; next counts only shortly before its crest (u > 0.8).
// front: length of the crest's front edge in wave periods; a pixel wider than a wave (76 wu and more) counts as one wave, so that the crest
// stands in full when the next one takes over.
SurfCrest ssCrest(float before, float now, float next, float u, float front) {
    SurfCrest c;
    float rise = smoothstep(0.0, min(front, 1.0), u), old = 1.0 - smoothstep(0.8, 1.0, u);
    c.fresh = now * exp(-6.0 * u) * rise * old;
    c.cover = max(c.fresh, max(0.88 * now * exp(-1.25 * u) * rise, 0.88 * before * exp(-1.25 * (1.0 + u)) * old));
    // The bore itself: a steep face ahead of the crest, a long back behind it.
    float face = smoothstep(0.86, 0.985, u) * (1.0 - smoothstep(0.985, 1.0, u));
    c.slope = 0.05 * now * exp(-5.0 * u) * ssFirst(u) * (1.0 - smoothstep(0.6, 0.8, u)) - 0.22 * max(now, next) * face;
    return c;
}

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
float ssRunTop(float2 shoreP, float n, float strength) {   // highest point of wave n on the sand (wu above still water)
    return SS_RUNUP_WU * (0.22 + 0.95 * gs_noise2(shoreP / 105.0 + n * float2(3.71, 11.3))) * ssSetHeight(n) * strength;
}
float ssRunShape(float u) {   // 0 at the still waterline, 1 at the top: quick up, slow back
    float x = u < 0.26 ? (u - 0.26) / 0.26 : (u - 0.26) / 0.62;
    return saturate(1.0 - x * x);
}
struct SurfSand {
    float film;     // 1 where the running sheet of water covers the sand now
    float edge;     // the foam lip at the front of that sheet
    float lace;     // foam cover left on the sheet and at the top of the run (0..1, still to be cut by a foam pattern)
    float wet;      // 1 = just wetted .. 0 = dry
};
// z: height of the sand above still water. jitter: small ragged height offset. soft: height one pixel spans.
SurfSand ssSand(float2 shoreP, SurfWave w, float z, float jitter, float soft) {
    SurfSand s;
    float strength = lerp(0.38, 1.0, w.expo);
    float zj = z + jitter;
    float top0 = ssRunTop(shoreP, w.n, strength), top1 = ssRunTop(shoreP, w.n - 1.0, strength), top2 = ssRunTop(shoreP, w.n - 2.0, strength);
    float front = top0 * ssRunShape(w.u);
    float e = 0.10 + soft;
    s.film = 1.0 - smoothstep(front - e, front + e, zj);
    float up = 1.0 - smoothstep(0.24, 0.50, w.u);
    float lip = saturate(1.0 - abs(zj - front + 0.5 * e) / (0.22 + 1.5 * soft)) * smoothstep(0.02, 0.10, w.u);
    float patchy = lerp(0.12, 1.0, smoothstep(0.30, 0.62, gs_noise2(shoreP / 41.0 + w.n * float2(13.1, 5.7))));   // no even line along the coast
    s.edge = lip * lerp(0.25, 1.0, up) * smoothstep(0.1, 0.5, front) * strength * patchy;
    float behind = max(front - zj, 0.0);   // froth gathers at the front of the sheet; the water behind it is clear with a few threads
    s.lace = s.film * exp(-1.6 * w.u) * lerp(0.201897, 1.0, ssFirst(w.u)) * (0.55 * exp(-3.2 * behind) + 0.12) * strength;   // 0.201897 = exp(-1.6)
    // Wet up to the highest point of this wave so far, drying over the next two.
    float peak = w.u < 0.26 ? front : top0;
    const float k = 0.75;   // wide edges: the marks of the older waves melt into one soft wet slope, no lines along the shore
    float w0 = 1.0 - smoothstep(peak - 0.05, peak + k, zj);
    float w1 = (1.0 - smoothstep(top1 - 0.05, top1 + k + 0.2 * ssNext(w.u), zj)) * (1.0 - 0.42 * w.u);
    float w2 = (1.0 - smoothstep(top2 - 0.05, top2 + k + 0.2, zj)) * (0.58 - 0.30 * w.u);
    float damp = 0.28 * (1.0 - smoothstep(0.55 * SS_RUNUP_WU, 1.25 * SS_RUNUP_WU, zj));
    w2 = lerp(w2, min(w2, damp), smoothstep(0.8, 1.0, w.u));   // the oldest mark has melted into the damp sand when the next wave comes
    s.wet = max(max(w0, w1), max(w2, damp));
    return s;
}
// ---- ground pixel (terrain shaders) ----
struct SurfGround { float wet, gloss, film, foam, pale; };
// z: ground height above still water; downhill: unit vector to the water; tanS: tangent of the wide slope; px: world width of a pixel.
// open: ssOpenSea. Every mark of the waves is times open; still water (open 0) leaves only a thin damp line, and none of the wave work runs.
// Rock gets no run-up: a thin dark wet line at the water and above it a band the sea has washed pale.
// No value may end at a height: an edge there is a contour line along the shore (owner 12-22: never again). So the two ranges below reach past
// everything the sea can do, and what a wide pixel spreads higher than that fades out first.
static const float SS_SAND_TOP = 8.75;     // highest wet mark: 7.11 (run-up) + 0.95 (its soft edge) + 0.68 (jitter)
static const float SS_ROCK_TOP = 13.75;    // highest pale rock: 11 + 4 * 0.68
static const float SS_SEAM     = 0.5;      // depth (wu) over which the sheet of water on the sand passes into the sea
SurfGround ssGround(float2 wp, float height, float2 downhill, float tanS, float px, float time, float open) {
    SurfGround g; g.wet = 0.0; g.gloss = 0.0; g.film = 0.0; g.foam = 0.0; g.pale = 0.0;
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
        SurfWave w = ssWave(wp + downhill * (z / max(tanS, 0.05)), -downhill, 1.0, time);
        SurfSand s = ssSand(wp + downhill * (z / max(tanS, 0.05)), w, z, ragged * smoothstep(0.0, 0.8, z), px * min(tanS, 0.6));
        // Froth threads: ridges of two noises, their mean where a pixel is wider than a thread.
        float r1 = abs(gs_noise2(wp / 6.1 + 9.0) - 0.5), r2 = abs(gs_noise2(float2(0.8 * wp.x + 0.6 * wp.y, 0.8 * wp.y - 0.6 * wp.x) / 12.3) - 0.5);
        float threads = lerp(1.0 - smoothstep(0.02, 0.15, min(r1, r2)), 0.40, smoothstep(1.5, 5.0, px));
        float sand = 1.0 - steep, low = 1.0 - smoothstep(7.0, SS_SAND_TOP, z);
        g.film = s.film * low * sand;
        g.wet = max(g.wet, s.wet * sand);
        g.gloss = max(g.gloss, saturate(max(s.film * low, (s.wet - 0.55) * 2.2)) * sand);
        g.foam = saturate(s.edge * lerp(0.45, 1.0, threads) + s.lace * lerp(threads, 1.0, 0.25 * s.lace)) * 0.8 * low * sand;
    }
    g.wet *= open; g.gloss *= open; g.film *= open; g.foam *= open; g.pale *= open;
    if (open < 1.0) {   // still water: the ground is damp a hand's breadth above the water, no wide wet band
        float still = (1.0 - smoothstep(0.15, 1.1, z + 0.5 * ragged * smoothstep(0.0, 0.8, z))) * (1.0 - open);
        g.wet = max(g.wet, still);
    }
    // At the still waterline both sides agree: everything there is wet, and the sheet of water goes on a little way under the sea.
    g.wet = height > 0.0 ? max(g.wet, 1.0 - smoothstep(0.0, SS_SEAM, height)) : bed;
    float under = 1.0 - smoothstep(0.0, SS_SEAM, -height);
    g.film *= under; g.gloss *= under; g.foam *= under;
    return g;
}
#endif
