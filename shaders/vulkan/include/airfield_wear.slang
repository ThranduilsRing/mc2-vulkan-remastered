// airfield_wear.slang -- wear mask of mc2_01's abandoned airfield. ONE source for the CPU (RenderCore/AirfieldWear.h includes this file)
// and the ground shader (terrain/concrete_detail.slang): grass blades, soil and cracks fall on the same places.
// Scalar float / uint code only, so it is valid C++ and Slang. Units: world units (5 = 1 m). d = distance inward from the nearest
// edge of concrete or road (0 outside). No sin-based noise: an integer hash.
#ifndef MC2_AIRFIELD_WEAR_SLANG
#define MC2_AIRFIELD_WEAR_SLANG
#ifndef AW_FN
#define AW_FN
#endif

static const float AW_X0 = 1900.0f;       // airfield rectangle (mc2_01)
static const float AW_Y0 = -2000.0f;
static const float AW_CELL = 8.0f;        // edge-distance table cell
static const int AW_NX = 325;             // cells east
static const int AW_NY = 513;             // cells north
static const float AW_SLAB = 64.0f;       // slab joint spacing, on the tile grid

AW_FN float awSat(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
AW_FN float awMax(float a, float b) { return a > b ? a : b; }
AW_FN float awMin(float a, float b) { return a < b ? a : b; }
AW_FN float awMix(float a, float b, float t) { return a + (b - a) * t; }

AW_FN float awHash(int x, int y, int seed) {
    uint h = uint(x) * 0x8da6b343u ^ uint(y) * 0xd8163841u ^ uint(seed) * 0xcb1ab31fu;
    h ^= h >> 15u; h *= 0x2c1b3c6du; h ^= h >> 12u; h *= 0x297a2d39u; h ^= h >> 15u;
    return float(h >> 8u) * (1.0f / 16777216.0f);
}

// Value noise 0..1 of the given period.
AW_FN float awNoise(float x, float y, float period, int seed) {
    float px = x / period, py = y / period;
    float fx = floor(px), fy = floor(py);
    int ix = int(fx), iy = int(fy);
    float tx = px - fx, ty = py - fy;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    return awMix(awMix(awHash(ix, iy, seed), awHash(ix + 1, iy, seed), tx),
                 awMix(awHash(ix, iy + 1, seed), awHash(ix + 1, iy + 1, seed), tx), ty);
}

// 1 at the middle of a rubble heap, 0 outside it. At most one heap per 220 wu square; rubble is placed on these, grass keeps off them.
AW_FN float awHeap(float x, float y) {
    float cx = floor(x / 220.0f), cy = floor(y / 220.0f);
    int ix = int(cx), iy = int(cy);
    if (awHash(ix, iy, 21) > 0.4f) return 0.0f;
    float dx = x - (cx + 0.2f + 0.6f * awHash(ix, iy, 22)) * 220.0f;
    float dy = y - (cy + 0.2f + 0.6f * awHash(ix, iy, 23)) * 220.0f;
    float r = 10.0f + 16.0f * awHash(ix, iy, 24);
    return awSat(1.0f - sqrt(dx * dx + dy * dy) / r);
}

struct AirfieldWear {
    float wear;    // large irregular worn zones (20..60 m)
    float soil;    // dirt: only where it gathers (joints, cracks, foot of walls)
    float crack;   // open crack line
    float grass;   // how much grass may stand here
    float strong;  // how strongly the scan's own brightness shows
    float tone;    // brightness: gentle bleaching and staining, contact shade at walls
    float gone;    // 1 = the slab is broken away here: gravel and the ground outside
    float old;     // 1 = the older, coarse concrete with exposed stones (zones and repair fields)
    float rust;    // short brown water runs at the foot of walls
    float straw;   // pale dry grass painted into joints and cracks (also on the runway, where no blades stand)
    float edge;    // signed distance from the slab's broken border in wu (> 0 on the slab)
};

// The two runways as they lie in mc2_01's map: the overlay tiles are 128 wu wide, the painted asphalt in them 76
// (measured with world grid lines in the picture): north-south about x 3518, east-west about y -577.
AW_FN bool awRunwayNorth(float x, float y) { return abs(x - 3518.0f) < 64.0f && y > -1660.0f && y < 252.0f; }
AW_FN bool awRunwayEast(float x, float y) { return abs(y + 577.0f) < 64.0f && x > 2432.0f && x < 4088.0f; }
AW_FN bool awRunway(float x, float y) { return awRunwayNorth(x, y) || awRunwayEast(x, y); }
// Which run a point of the asphalt belongs to (the crossing is split along its diagonals).
AW_FN bool awAlongNorth(float x, float y) { return awRunwayNorth(x, y) && !(awRunwayEast(x, y) && abs(x - 3518.0f) > abs(y + 577.0f)); }
// Signed distance to the asphalt's edge (> 0 on the asphalt), the crossing's corners rounded, the edge slightly broken.
AW_FN float awAsphalt(float x, float y) {
    float a = awRunwayNorth(x, y) ? 36.0f - abs(x - 3518.0f) : -99.0f;
    float b = awRunwayEast(x, y) ? 36.0f - abs(y + 577.0f) : -99.0f;
    float e = awMax(a, b);
    if (e < 0.0f && a > -16.0f && b > -16.0f) e = sqrt((16.0f + a) * (16.0f + a) + (16.0f + b) * (16.0f + b)) - 16.0f;
    return e + (awNoise(x, y, 7.0f, 97) - 0.5f) * 1.4f + (awNoise(x, y, 2.5f, 98) - 0.5f) * 0.9f;
}

// One painted cross of a closed runway at (u, v) from its middle: two bars 3.2 m wide at 45 degrees, tips cut straight,
// each turned by a degree or two as if painted by hand. soft = pixel width in wu. Returns the paint's coverage.
AW_FN float awBars(float u, float v, float turn, float soft) {
    float best = 0.0f;
    for (int k = 0; k < 2; ++k) {
        float sx = 0.7071f - 0.7071f * turn, sy = 0.7071f + 0.7071f * turn;   // the bar's own axis (small turn)
        if (k == 1) { sx = -sx; }
        float along = u * sx + v * sy, side = v * sx - u * sy;
        float c = awSat((8.0f - abs(side)) / soft + 0.5f) * awSat((50.0f - abs(along)) / soft + 0.5f);
        best = awMax(best, c);
    }
    return best;
}

// Crosses near both ends of each runway and between them; none on the crossing, the numbers or the threshold bars.
AW_FN float awCross(float x, float y, float soft) {
    float best = 0.0f;
    if (awRunwayNorth(x, y)) {
        float at = y < -1220.0f ? -1420.0f : (y < -780.0f ? -1000.0f : (y < -100.0f ? -290.0f : 30.0f));
        best = awBars(x - 3518.0f, y - at, (awHash(int(at), 1, 80) - 0.5f) * 0.06f, soft);
    } else if (abs(y + 577.0f) < 64.0f) {
        float at = x < 2860.0f ? 2670.0f : (x < 3480.0f ? 3070.0f : 3850.0f);
        best = awBars(x - at, y + 577.0f, (awHash(int(at), 2, 80) - 0.5f) * 0.06f, soft);
    }
    return best;
}

// One silt patch lying along a pad joint: half length `len`, half width 6, the border ragged.
AW_FN float awPatch(float x, float y, float cx, float cy, float len, float rag) {
    float u = (x - cx) / 6.0f, v = (y - cy) / len;
    return awSat((1.0f + rag - u * u - v * v) * 1.5f);
}
// The whole field has seven, all on the north-south pad joints (x a multiple of 32).
AW_FN float awSilt(float x, float y, float rag) {
    float s = awMax(awPatch(x, y, 2688.0f, -808.0f, 17.0f, rag), awPatch(x, y, 2912.0f, -700.0f, 11.0f, rag));
    s = awMax(s, awMax(awPatch(x, y, 2400.0f, -1010.0f, 14.0f, rag), awPatch(x, y, 3200.0f, -452.0f, 9.0f, rag)));
    s = awMax(s, awMax(awPatch(x, y, 3008.0f, -230.0f, 15.0f, rag), awPatch(x, y, 3392.0f, -906.0f, 18.0f, rag)));
    return awMax(s, awPatch(x, y, 3648.0f, -380.0f, 10.0f, rag));
}

// noGrass: runway and road surface. Age shows as LINES (joints, branching cracks, straw in them), the tone stays calm.
AW_FN AirfieldWear awEval(float x, float y, float d, float noGrass) {
    AirfieldWear o;
    float inside = awSat(d * 0.6f);
    o.wear = awSat((0.65f * awNoise(x, y, 230.0f, 1) + 0.35f * awNoise(x, y, 90.0f, 2) - 0.42f) / 0.18f);
    float fine = awNoise(x, y, 22.0f, 3), fine2 = awNoise(x, y, 9.0f, 4), grain = awNoise(x, y, 3.5f, 30);
    // grass grows over the edge in tongues (.5..3 m), here and there a deep bite; slab corners near the edge are broken off
    float tongue = awSat((awNoise(x, y, 26.0f, 5) - 0.42f) / 0.25f);
    float depth = 2.0f + 14.0f * tongue * (0.4f + 0.6f * awNoise(x, y, 90.0f, 25)) + 13.0f * awSat((awNoise(x, y, 130.0f, 52) - 0.66f) / 0.1f);
    float torn = d + (fine2 - 0.5f) * 7.0f + (grain - 0.5f) * 5.0f;
    // s = signed distance from the slab's broken border (> 0 on the slab)
    float s = torn - depth;
    float cx = x - floor(x / AW_SLAB + 0.5f) * AW_SLAB, cy = y - floor(y / AW_SLAB + 0.5f) * AW_SLAB;
    int kx = int(floor(x / AW_SLAB + 0.5f)), ky = int(floor(y / AW_SLAB + 0.5f));
    if (d < 29.0f && awHash(kx, ky, 26) < 0.4f) {
        float corner = abs(cx) + abs(cy) + (fine2 - 0.5f) * 7.0f + (grain - 0.5f) * 3.0f, size = 9.0f + 15.0f * awHash(kx, ky, 27);
        s = awMin(s, corner - size);
    }
    // for stretches the border follows the joints: whole slabs are gone, straight sides of 6 m
    float sx = floor(x / 32.0f), sy = floor(y / 32.0f);
    // (not on the road that leaves the field to the north: two slabs wide, a missing one reads as a square hole)
    if (y < 200.0f && d < 30.0f && awHash(int(sx), int(sy), 93) < 0.45f && awNoise(sx * 32.0f, sy * 32.0f, 130.0f, 92) > 0.56f) {
        float wobble = (fine2 - 0.5f) * 2.5f + (grain - 0.5f) * 1.6f;
        s = awMin(s, awMax(abs(x - sx * 32.0f - 16.0f), abs(y - sy * 32.0f - 16.0f)) - 15.6f + wobble);
    }
    // loose broken pieces lying just off the edge (about three in 10 m)
    if (s < -1.5f && s > -10.0f) {
        float px = floor(x / 9.0f), py = floor(y / 9.0f);
        float ax = x - (px + 0.3f + 0.4f * awHash(int(px), int(py), 99)) * 9.0f, ay = y - (py + 0.3f + 0.4f * awHash(int(py), int(px), 100)) * 9.0f;
        if (awHash(int(px), int(py), 101) < 0.28f && abs(ax) * 0.8f + abs(ay) + (grain - 0.5f) * 2.0f < 1.2f + 2.0f * awHash(int(px), int(py), 102)) s = 1.0f;
    }
    float gone = awSat(0.5f - s * 1.2f);
    // joints: on the slab grid but uneven, wandering and broken
    float wx = x + (awNoise(x, y, 23.0f, 55) - 0.5f) * 5.0f + (grain - 0.5f) * 1.6f;
    float wy = y + (awNoise(y, x, 23.0f, 61) - 0.5f) * 5.0f + (grain - 0.5f) * 1.6f;
    float jx = wx - floor(wx / AW_SLAB + 0.5f) * AW_SLAB, jy = wy - floor(wy / AW_SLAB + 0.5f) * AW_SLAB;
    float wide = 0.45f + 0.8f * awSat((fine2 - 0.35f) * 2.0f);
    float joint = awSat((wide - awMin(abs(jx), abs(jy))) * 1.6f + 0.5f) * awSat((awNoise(x, y, 37.0f, 6) - 0.26f) / 0.12f) * inside;
    // (cracks inside a slab come from the scans, not from here)
    float tuft = awSat((awNoise(x, y, 4.5f, 63) + (awNoise(x, y, 19.0f, 56) - 0.5f) * 0.9f - 0.30f) * 4.0f);
    // pads: slabs of 6.4 m; grass mostly in the long joints (about a quarter of all), the cross joints thin and dark
    // every other long joint a hairline, and the strength changes along each line
    float line = awHash(int(floor(wx / 32.0f + 0.5f)), 3, 86);
    float varies = 0.35f + 0.65f * awSat((awNoise(x, y, 47.0f, 6) - 0.25f) * 2.0f);
    float longW = line < 0.5f ? 0.25f : 0.85f * wide;
    float longJ = awSat((longW - abs(wx - floor(wx / 32.0f + 0.5f) * 32.0f)) * 1.6f + 0.5f) * inside * varies;
    float crossJ = awSat((0.40f - abs(wy - floor(wy / 32.0f + 0.5f) * 32.0f)) * 1.6f + 0.5f) * inside * awSat((awNoise(x, y, 61.0f, 75) - 0.28f) / 0.12f);
    float grows = awSat((awNoise(x, y, 33.0f, 76) - 0.50f) / 0.08f) * (line < 0.5f ? 0.35f : 1.0f);
    float foot = awMax(longJ, crossJ * 0.8f);                                             // the dark line of a joint
    float grown = awMax(longJ * grows, crossJ * awSat((grain - 0.68f) * 6.0f));
    if (noGrass > 0.5f) {
        // runway and roads: a net of joints, long ones along the run every 6.4 m, staggered cross joints, a few diagonals;
        // the cracks between them are hairlines without grass. mc2_01: the north-south strips lie about x 3520.
        bool north = awAlongNorth(x, y);
        float run = north ? wy : wx, over_ = north ? wx - 3518.0f : wy + 577.0f;
        over_ += (awNoise(run, 0.0f, 27.0f, 66) - 0.5f) * 4.0f;
        float lane = floor(over_ / 32.0f + 0.5f);
        float along = abs(over_ - lane * 32.0f);
        float shifted = run + awHash(int(floor(over_ / 32.0f)), 5, 67) * 56.0f + (awNoise(over_, 0.0f, 13.0f, 68) - 0.5f) * 5.0f;
        float across = abs(shifted - floor(shifted / 56.0f + 0.5f) * 56.0f);
        float slant = run + over_ * 1.3f + (grain - 0.5f) * 3.0f;
        float diag = awSat((awNoise(x, y, 120.0f, 69) - 0.62f) * 12.0f) > 0.5f ? abs(slant - floor(slant / 170.0f + 0.5f) * 170.0f) : 99.0f;
        float near2 = awMin(awMin(along, across), diag);
        float half = 0.40f + 0.6f * awSat((fine2 - 0.3f) * 1.8f) + (along < 3.0f && across < 3.0f ? 0.6f : 0.0f);
        float broken = awSat((awNoise(x, y, 41.0f, 70) - 0.22f) / 0.12f);
        grown = awSat((half - near2) * 1.7f + 0.5f) * broken * inside * awSat((awNoise(x, y, 33.0f, 76) - 0.42f) / 0.08f);
        foot = awSat((half + 0.7f - near2) * 1.7f + 0.5f) * broken * inside;
    }
    o.crack = foot * 0.9f * (1.0f - gone);
    // a thin brown border where the slab sinks under the grass
    float fringe = awSat(1.0f - (torn - depth) / 4.5f) * inside * awSat(0.3f + (grain - 0.4f) * 3.0f);
    // the strip's width runs uneven down to nothing
    o.straw = awMax(grown * tuft * awSat(awNoise(x, y, 11.0f, 91) * 3.0f - 0.7f), fringe) * (1.0f - gone);
    // silt: seven patches on the field, each lying on a joint. Else dirt only as a line at the foot of things (awWall).
    float silt = awSilt(x, y, (awNoise(x, y, 5.0f, 77) - 0.5f) * 1.1f + (grain - 0.5f) * 0.6f) * inside * (1.0f - noGrass) * (1.0f - gone);
    o.soil = silt * 0.75f;
    // dirt film on the slab's first 2 to 8 m from the broken edge
    float film = awSat(1.0f - s / (10.0f + 28.0f * fine)) * awSat((awNoise(x, y, 7.0f, 94) - 0.42f) * 3.0f) * (1.0f - noGrass) * (1.0f - gone);
    o.soil = awMax(o.soil, film * 0.45f);
    // where grass tufts may stand: full on the ground side, falling over the slab's first 4 m, and in every joint and crack
    float g = awMax(awMax(o.straw, o.crack), awMax(gone, awSat(1.0f - s / 20.0f) * inside));
    o.grass = g * inside * awSat(1.0f - 2.5f * awHeap(x, y));   // 0 off the hard surface: the meadow there is not ours
    o.edge = s;
    o.strong = inside * 0.7f;
    o.gone = gone;
    o.old = 0.0f;
    o.tone = 1.0f;
    if (noGrass > 0.5f) {
        // the dark top layer peeled off in angular pieces that follow the joints, clustered, with torn borders
        float px = floor((x + (awNoise(x, y, 31.0f, 57) - 0.5f) * 20.0f + (grain - 0.5f) * 3.0f) / 32.0f);
        float py = floor((y + (awNoise(x, y, 29.0f, 58) - 0.5f) * 20.0f + (fine2 - 0.5f) * 5.0f) / 21.0f);
        float cluster = awSat((awNoise(x, y, 190.0f, 59) - 0.46f) / 0.2f);
        o.old = (awHash(int(px), int(py), 60) < 0.35f * cluster && inside > 0.5f) ? 1.0f : 0.0f;
        // weak lengthwise wear and darker repair coats with soft ends, along the run
        bool north = awAlongNorth(x, y);
        float run = north ? y : x, side = north ? x : y;
        float streak = awNoise(side * 9.0f, run, 190.0f, 71) - 0.5f;
        float coat = awSat((awNoise(side * 2.0f, run * 0.6f + (grain - 0.5f) * 6.0f, 60.0f, 72) - 0.68f) * 9.0f);
        o.tone = (1.0f + 0.22f * streak) * (1.0f - 0.17f * coat);
        // at the crossing the two runs' wear fades out over 8 m, so no step where one hands over to the other
        float fade = awSat((awMax(abs(x - 3518.0f), abs(y + 577.0f)) - 38.0f) / 45.0f);
        o.tone = 1.0f + (o.tone - 1.0f) * fade;
        if (fade < 0.6f) o.old = 0.0f;
    } else {
        // bleached pads with a few ragged dark weathering blotches
        float blot = awSat((awNoise(x + (fine - 0.5f) * 20.0f, y + (fine2 - 0.5f) * 20.0f, 34.0f, 42) + (grain - 0.5f) * 0.3f - 0.66f) * 6.0f)
            * awSat((awNoise(x, y, 170.0f, 43) - 0.40f) / 0.2f);
        o.tone = (y > -600.0f ? 1.04f : 0.95f) * (1.0f - 0.16f * blot);   // whole pads of two ages, never slab by slab
    }
    o.rust = 0.0f;
    return o;
}

// The foot of a building, tent, fence or wreck: w = distance to its outline in wu (15 = none near). Drifts of dirt .5 to 2 m
// with tufts, a soft dark contact, short brown water runs.
AW_FN AirfieldWear awWall(AirfieldWear o, float x, float y, float w) {
    if (w >= 14.9f) return o;
    float fine = awNoise(x, y, 17.0f, 49), grain = awNoise(x, y, 3.5f, 30);
    // .15 to .6 m, broken, much stronger on one side of a thing than on the other
    float reach = (0.8f + 2.2f * awSat((fine - 0.25f) * 1.6f)) * (0.3f + 1.4f * awNoise(x, y, 35.0f, 96));
    float drift = awSat((reach - w + (grain - 0.5f) * 2.0f) * 0.8f) * awSat((awNoise(x, y, 7.0f, 95) - 0.36f) * 4.0f);
    o.soil = awMax(o.soil, drift * 0.75f);
    o.tone *= 1.0f - 0.24f * awSat(1.0f - w / 5.0f);
    o.rust = awSat((awNoise(x, y, 7.0f, 51) - 0.66f) * 5.0f) * awSat(1.0f - w / 13.0f);
    o.gone = o.gone * awSat(w / 8.0f);
    o.old = o.old * awSat(w - 6.0f);
    return o;
}

// The worn colour of a painted colour (channel 0 = r, 1 = g, 2 = b). The shader and the grass blade feet use this same rule.
// Every tone is relative to the painted brightness, so night and shadow carry through.
AW_FN float awTint(float painted, float lum, int channel, float soil, float grass, float crack, float wear) {
    float soilTone = channel == 0 ? 0.82f : (channel == 1 ? 0.73f : 0.58f);
    float dryTone = channel == 0 ? 0.76f : (channel == 1 ? 0.64f : 0.45f);
    float dark = awSat((0.30f - lum) / 0.10f);                        // asphalt stays dark
    float v = awMix(painted, lum, dark * 0.5f) * (1.0f + dark * 0.06f);
    float ref = lum * (0.84f + 1.2f * dark);                          // straw and dirt: tan on concrete, pale on asphalt
    v = awMix(v, ref * soilTone, awSat(soil) * 0.9f);
    float open = awSat(crack) * (1.0f - awSat(grass));
    v *= 1.0f - 0.40f * open;
    return awMix(v, ref * dryTone, awSat(grass) * 0.9f);
}

// One table word: four corner bytes (00, 10, 01, 11); low half = edge distance / 2 wu, high half = distance to a wall in wu.
AW_FN float awCornerDist(uint word, float tx, float ty) {
    float a = float(word & 15u), b = float((word >> 8u) & 15u), c = float((word >> 16u) & 15u), e = float((word >> 24u) & 15u);
    return 2.0f * awMix(awMix(a, b, tx), awMix(c, e, tx), ty);
}
AW_FN float awCornerWall(uint word, float tx, float ty) {
    float a = float((word >> 4u) & 15u), b = float((word >> 12u) & 15u), c = float((word >> 20u) & 15u), e = float((word >> 28u) & 15u);
    return awMix(awMix(a, b, tx), awMix(c, e, tx), ty);
}
#endif
