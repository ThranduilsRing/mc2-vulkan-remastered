// WATER-SHORE-REDO (MC2_WATER_SHORE_VARIETY 5): one wave field shared by the water surface (water_geom.frag) and the beach and cliffs
// (terrain_tier1.frag, terrain_tier1_baked.frag). Every value is a pure function of world position and the shader clock: no history, no
// screen input, so nothing ghosts or crawls when the camera moves.
//
// How a real beach works, and what stands for it here:
//   arrive : the open-water main swell (gsElevation's train `a`, the owner's "fantastic" swell) is the only wave source.
//   bend   : toward the coast extra phase builds up along the shore normal, so the crests turn toward the beach and close up. The extra
//            wavenumber is bounded near the swell's own, so the crests can never close into rings along the depth contours.
//   break  : each wave n breaks at its own depth, drawn from noise over the coast and the wave number: an irregular line, never a contour.
//   run up : the bore of wave n climbs the sand to its own height and drains back; the sand stays dark until it dries.
// Needs gs_noise2 (terrain/water_reactive.slang).
#ifndef MC2_SHORE_SURF_SLANG
#define MC2_SHORE_SURF_SLANG

static const float SS_SCALE     = 14.0;     // world units per study unit: equal to kSwellScale in water_geom.frag
static const float SS_CLOCK     = 0.95;     // swell clock: a wave every 7.3 s (the study swell at 0.4 took 17.3 s, too slow for surf)
static const float SS_K0        = 0.0552;   // main swell wavenumber (1/wu), 114 wu long
static const float SS_BEND_WU   = 170.0;    // the bend starts this far from the waterline
static const float SS_BEND      = 0.066;    // extra shoreward wavenumber at the waterline (1/wu)
static const float SS_BREAK_WU  = 9.5;      // mean depth (wu) where a wave starts to break
static const float SS_RUNUP_WU  = 4.4;      // highest run-up above the still water (wu)
static const float SS_TWO_PI    = 6.2831853;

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
// Extra phase (radians) gathered between the bend line and the distance d from the waterline.
float ssBendPhase(float d) {
    float s = saturate(1.0 - d / SS_BEND_WU);
    return 0.5 * SS_BEND * SS_BEND_WU * s * s;
}
// toShore: unit vector to the beach. d: horizontal distance to the waterline (0 on the sand). coast: 0 where the seabed has no real slope.
SurfWave ssWave(float2 wp, float2 toShore, float d, float coast, float time) {
    SurfWave w;
    float t = time * SS_CLOCK + 7.38;
    float2 p = wp / SS_SCALE;
    float a = 0.72 * p.y + 0.28 * p.x - 0.91 * t + 0.32 * sin(0.19 * p.y - 0.23 * p.x);
    w.dir = ssSwellDir(wp);
    w.expo = smoothstep(-0.25, 0.7, dot(w.dir, toShore)) * coast;
    // The crest line is ragged: a slow meander and a small tear, both fixed to the seabed.
    float ragged = 1.9 * (gs_noise2(wp / 230.0 + 3.1) - 0.5) + 1.3 * (gs_noise2(wp / 52.0 + 17.0) - 0.5) + 0.55 * (gs_noise2(wp / 17.0 + 7.0) - 0.5);
    float psi = -(a + ssBendPhase(d) * lerp(0.35, 1.0, w.expo) * coast + ragged) / SS_TWO_PI;
    w.n = floor(psi); w.u = psi - w.n;
    return w;
}
float ssSetHeight(float n) { return 0.62 + 0.76 * gs_hash(float2(n, 5.0)); }   // sets: some waves are bigger than others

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
    // The line of froth the wave drops where it turns, and the lace that rides back with the sheet.
    float drop = saturate(1.0 - abs(zj - top0 * 0.97) / (0.20 + 1.5 * soft)) * smoothstep(0.24, 0.32, w.u) * exp(-2.6 * max(w.u - 0.28, 0.0));
    float drop1 = saturate(1.0 - abs(zj - top1 * 0.97) / (0.20 + 1.5 * soft)) * exp(-2.6 * (w.u + 0.72)) * (1.0 - s.film);
    float behind = max(front - zj, 0.0);   // froth gathers at the front of the sheet; the water behind it is clear with a few threads
    s.lace = max(s.film * exp(-1.6 * w.u) * (0.62 * exp(-3.2 * behind) + 0.16), 0.55 * max(drop, drop1)) * strength;
    // Wet up to the highest point of this wave so far, drying over the next two.
    float peak = w.u < 0.26 ? front : top0;
    const float k = 0.30;
    float w0 = 1.0 - smoothstep(peak - 0.05, peak + k, zj);
    float w1 = (1.0 - smoothstep(top1 - 0.05, top1 + k, zj)) * (1.0 - 0.42 * w.u);
    float w2 = (1.0 - smoothstep(top2 - 0.05, top2 + k + 0.2, zj)) * (0.58 - 0.30 * w.u);
    float damp = 0.28 * (1.0 - smoothstep(0.55 * SS_RUNUP_WU, 1.25 * SS_RUNUP_WU, zj));
    s.wet = max(max(w0, w1), max(w2, damp));
    return s;
}
// ---- ground pixel (terrain shaders) ----
struct SurfGround { float wet, gloss, film, foam; };
// z: ground height above still water; downhill: unit vector to the water; tanS: tangent of the wide slope; px: world width of a pixel.
// A steep shore gets a splash zone instead of a run-up: the same wave climbs higher, leaves a wet band and white water, no film.
SurfGround ssGround(float2 wp, float z, float2 downhill, float tanS, float px, float time) {
    SurfGround g; g.wet = 0.0; g.gloss = 0.0; g.film = 0.0; g.foam = 0.0;
    float steep = smoothstep(0.30, 0.65, tanS);
    if (z >= lerp(7.0, 17.0, steep)) return g;
    if (z <= 0.0) { g.wet = lerp(1.0, 0.35, smoothstep(0.0, 9.0, -z)); return g; }   // the bed under clear water keeps more of the sand's light
    float run = z / max(tanS, 0.05);
    float2 shoreP = wp + downhill * run;
    SurfWave w = ssWave(shoreP, -downhill, 0.0, 1.0, time);
    float ragged = (gs_noise2(wp / 23.0) - 0.5) * 0.9 + (gs_noise2(wp / 7.7 + 4.0) - 0.5) * 0.45;
    SurfSand s = ssSand(shoreP, w, z * lerp(1.0, 0.42, steep), ragged * lerp(1.0, 1.7, steep) * smoothstep(0.0, 0.8, z), px * min(tanS, 0.6));
    // Froth threads: ridges of two noises, their mean where a pixel is wider than a thread.
    float r1 = abs(gs_noise2(wp / 6.1 + 9.0) - 0.5), r2 = abs(gs_noise2(float2(0.8 * wp.x + 0.6 * wp.y, 0.8 * wp.y - 0.6 * wp.x) / 12.3) - 0.5);
    float threads = lerp(1.0 - smoothstep(0.02, 0.15, min(r1, r2)), 0.40, smoothstep(1.5, 5.0, px));
    g.film = s.film * (1.0 - steep);
    g.wet = s.wet;
    g.gloss = saturate(max(s.film, (s.wet - 0.55) * 2.2)) * (1.0 - 0.5 * steep);
    g.foam = saturate(s.edge * lerp(0.45, 1.0, threads) + s.lace * lerp(threads, 1.0, 0.25 * s.lace));
    return g;
}
#endif
