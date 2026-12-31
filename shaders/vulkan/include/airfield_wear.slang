// airfield_wear.slang -- wear mask of mc2_01's abandoned airfield. ONE source for the CPU (RenderCore/AirfieldWear.h includes this file)
// and the ground shader (terrain/concrete_detail.slang): grass blades, soil and cracks fall on the same places.
// Scalar float / uint code only, so it is valid C++ and Slang. Units: world units (5 = 1 m). d = distance inward from the nearest
// edge of concrete or road (0 outside). No sin-based noise: a float hash
// whose steps round alike on both sides (awMul, awAdd).
#ifndef MC2_AIRFIELD_WEAR_SLANG
#define MC2_AIRFIELD_WEAR_SLANG
#ifndef AW_FN
#define AW_FN
#endif
#ifndef AW_OUTF
#define AW_OUTF out float   // C++ (RenderCore/AirfieldWear.h) makes it a reference
#endif

// The rectangle of the worn paving: AW_X0, AW_Y0 its south-west corner, AW_NX, AW_NY its cells east and north. The includer defines them,
// because each mission has its own (airfield_sites.slang), and AW_HOME: true on mc2_01, whose runways and dirt lie at fixed places,
// and AW_AMOUNT: how worn the place is, 1 or 0.5.
static const float AW_CELL = 8.0f;        // edge-distance table cell
static const float AW_SLAB = 64.0f;       // slab joint spacing, on the tile grid

AW_FN float awSat(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
AW_FN float awMax(float a, float b) { return a > b ? a : b; }
AW_FN float awMin(float a, float b) { return a < b ? a : b; }
AW_FN float awMix(float a, float b, float t) { return a + (b - a) * t; }

// One multiply, one add, never fused or regrouped by a driver: awHash is floor()ed and compared on both sides, so both must round alike.
// slangc drops `precise`, hence the instructions. The C++ build has no fused multiply-add (cmake/Mc2SimFpContract.cmake).
#ifdef __cplusplus
AW_FN float awMul(float a, float b) { return a * b; }
AW_FN float awAdd(float a, float b) { return a + b; }
#else
float awMul(float a, float b) {
    return spirv_asm { %r : $$float = OpFMul $a $b; OpDecorate %r NoContraction; result : $$float = OpCopyObject %r; };
}
float awAdd(float a, float b) {
    return spirv_asm { %r : $$float = OpFAdd $a $b; OpDecorate %r NoContraction; result : $$float = OpCopyObject %r; };
}
#endif

AW_FN float awHash(int x, int y, int seed) {
    // float arithmetic only: integer multiplies run at a quarter of the rate on the GPU, and the noise was most of the cost
    float a = awMul(float(x), 0.1031f), b = awMul(float(y), 0.1030f), c = awMul(float(seed), 0.0973f);
    a -= floor(a); b -= floor(b); c -= floor(c);
    float k = awAdd(awAdd(awMul(a, awAdd(c, 31.32f)), awMul(b, awAdd(b, 31.32f))), awMul(c, awAdd(a, 31.32f)));
    float h = awMul(awAdd(awAdd(a, k), awAdd(b, k)), awAdd(c, k));
    return h - floor(h);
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

// How much of the pad slab joint nearest to this point is drawn: the ground fades its joints by it and the joint weeds follow. One slow
// noise per joint line, read along it, so a joint comes and goes anywhere on its length; the north-south lines (the paving lanes'
// seams) stay stronger, about half of the cross joints nearly vanish. Continuous in the noise, so awHash is all that must round alike.
AW_FN float awPadVis(float x, float y) {
    float kx = floor(x / 32.0f + 0.5f), ky = floor(y / 32.0f + 0.5f);
    bool seam = abs(x - kx * 32.0f) < abs(y - ky * 32.0f);
    float n = awNoise(seam ? kx * 517.0f : x, seam ? y : ky * 517.0f, 90.0f, 132);
    return (seam ? 0.35f + 0.65f * awSat((n - 0.35f) * 2.5f) : awSat((n - 0.45f) * 3.0f)) * (0.4f + 0.6f * AW_AMOUNT);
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
AW_FN bool awRunwayNorth(float x, float y) { return AW_HOME && abs(x - 3518.0f) < 64.0f && y > -1660.0f && y < 252.0f; }
AW_FN bool awRunwayEast(float x, float y) { return AW_HOME && abs(y + 577.0f) < 64.0f && x > 2432.0f && x < 4088.0f; }
AW_FN bool awRunway(float x, float y) { return awRunwayNorth(x, y) || awRunwayEast(x, y); }
// Which run a point of the asphalt belongs to (the crossing is split along its diagonals).
AW_FN bool awAlongNorth(float x, float y) { return awRunwayNorth(x, y) && !(awRunwayEast(x, y) && abs(x - 3518.0f) > abs(y + 577.0f)); }
// Signed distance to the asphalt's edge (> 0 on the asphalt), the crossing's corners rounded, the edge slightly broken.
AW_FN float awAsphalt(float x, float y) {
    float a = awRunwayNorth(x, y) ? 36.0f - abs(x - 3518.0f) : -99.0f;
    float b = awRunwayEast(x, y) ? 36.0f - abs(y + 577.0f) : -99.0f;
    float e = awMax(a, b);
    if (e < 0.0f && a > -16.0f && b > -16.0f) e = sqrt((16.0f + a) * (16.0f + a) + (16.0f + b) * (16.0f + b)) - 16.0f;
    if (e > 4.5f || e < -4.5f) return e;   // the fray matters only at the edge
    return e + (awNoise(x, y, 7.0f, 97) - 0.5f) * 1.4f + (awNoise(x, y, 2.5f, 98) - 0.5f) * 0.9f;
}

// The two light stock road strips west of the north-south runway (mc2_01), old asphalt like the rest.
AW_FN bool awStrip(float x, float y) {
    return AW_HOME && ((abs(x - 3648.0f) < 20.0f && y > -325.0f && y < 1200.0f) || (x > 3660.0f && x < 3910.0f && y > 46.0f && y < 84.0f));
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
    if (!AW_HOME) return 0.0f;
    float s = awMax(awPatch(x, y, 2688.0f, -808.0f, 17.0f, rag), awPatch(x, y, 2912.0f, -700.0f, 11.0f, rag));
    s = awMax(s, awMax(awPatch(x, y, 2400.0f, -1010.0f, 14.0f, rag), awPatch(x, y, 3200.0f, -452.0f, 9.0f, rag)));
    s = awMax(s, awMax(awPatch(x, y, 3008.0f, -230.0f, 15.0f, rag), awPatch(x, y, 3392.0f, -906.0f, 18.0f, rag)));
    return awMax(s, awPatch(x, y, 3648.0f, -380.0f, 10.0f, rag));
}

// The slab's broken border: signed distance in wu (> 0 on the slab). `fray` returns the same before whole slabs, corners and
// loose pieces. fine2 = noise(9, 4), grain = noise(3.5, 30).
// Without trees the slabs end nearly whole, slightly chipped; `tree` (0..1) brings the deep bites and missing slabs.
AW_FN float awBorder(float x, float y, float d, float fine2, float grain, float tree, AW_OUTF fray) {
    // grass grows over the edge in tongues (.5..3 m), here and there a deep bite; slab corners near the edge are broken off
    float tongue = awSat((awNoise(x, y, 26.0f, 5) - 0.42f) / 0.25f);
    if (tongue > 0.0f) tongue *= 0.4f + 0.6f * awNoise(x, y, 90.0f, 25);
    float depth = 1.0f + 4.0f * tongue + tree * (5.0f + 9.0f * tongue);   // deeper holes read as paint on the slab
    float torn = d + (fine2 - 0.5f) * (3.0f + 4.0f * tree) + (grain - 0.5f) * (2.0f + 3.0f * tree);
    float s = torn - depth;
    s = awMix(d, s, AW_AMOUNT);
    fray = s;
    float cx = x - floor(x / AW_SLAB + 0.5f) * AW_SLAB, cy = y - floor(y / AW_SLAB + 0.5f) * AW_SLAB;
    int kx = int(floor(x / AW_SLAB + 0.5f)), ky = int(floor(y / AW_SLAB + 0.5f));
    if (d < 29.0f && awHash(kx, ky, 26) < (0.15f + 0.3f * tree) * AW_AMOUNT) {
        float corner = abs(cx) + abs(cy) + (fine2 - 0.5f) * 5.0f + (grain - 0.5f) * 3.0f, size = 4.0f + (4.0f + 16.0f * tree) * awHash(kx, ky, 27);
        s = awMin(s, corner - size);
    }
    // (s also decides where the border is for the ground pass; awEval adds nothing to it after this function)
    // for stretches the border follows the joints: whole slabs are gone, straight sides of 6 m
    float sx = floor(x / 32.0f), sy = floor(y / 32.0f);
    // (not on the road that leaves the field to the north: two slabs wide, a missing one reads as a square hole)
    if (y < 200.0f && d < 14.0f && tree > 0.6f &&awHash(int(sx), int(sy), 93) < 0.3f && awNoise(sx * 32.0f, sy * 32.0f, 130.0f, 92) > 0.56f) {
        float wobble = (fine2 - 0.5f) * 2.5f + (grain - 0.5f) * 1.6f;
        s = awMin(s, awMax(abs(x - sx * 32.0f - 16.0f), abs(y - sy * 32.0f - 16.0f)) - 15.6f + wobble);
    }
    // the edge breaks along angled plates (about 4 by 3 m, turned 30 degrees), never in right-angled steps
    if (s > -12.0f && s < 12.0f)
        s += (awHash(int(floor((0.866f * x + 0.5f * y) / 21.0f)), int(floor((0.866f * y - 0.5f * x) / 15.0f)), 160) - 0.5f) * (2.0f + 11.0f * tree) * AW_AMOUNT;
    // the table's distance ends at 30: from there on the concrete is whole, whatever the noise says (no holes in the open)
    s = awMax(s, (d - 27.0f) * 6.0f);
    // loose broken pieces lying just off the edge (about three in 10 m)
    if (s < -1.5f && s > -10.0f && tree > 0.25f) {
        float px = floor(x / 9.0f), py = floor(y / 9.0f);
        float ax = x - (px + 0.3f + 0.4f * awHash(int(px), int(py), 99)) * 9.0f, ay = y - (py + 0.3f + 0.4f * awHash(int(py), int(px), 100)) * 9.0f;
        if (awHash(int(px), int(py), 101) < 0.28f && abs(ax) * 0.8f + abs(ay) + (grain - 0.5f) * 2.0f < 1.2f + 2.0f * awHash(int(px), int(py), 102)) s = 1.0f;
    }
    return s;
}

// noGrass: runway and road surface. Age shows as LINES (joints, branching cracks, straw in them), the tone stays calm.
// Noise is only asked where it can change something: this runs for every concrete pixel.
AW_FN AirfieldWear awEval(float x, float y, float d, float noGrass, float tree) {
    AirfieldWear o;
    float inside = awSat(d * 0.6f);
    o.wear = 0.0f;
    // far inside a slab field and away from trees nothing of the broken border shows (the table ends at 30 wu): its noise
    // is not computed there. The pads' stains compute theirs only where a stain can lie.
    float fine2 = 0.5f, grain = 0.5f;
    float fray = 25.0f, s = 25.0f;
    bool border = d < 29.9f || tree > 0.0f;
    if (border) {
        fine2 = awNoise(x, y, 9.0f, 4);
        grain = awNoise(x, y, 3.5f, 30);
        s = awBorder(x, y, d, fine2, grain, tree, fray);
    }
    float gone = awSat(0.5f - s * 1.2f);
    // joints and cracks are the cooked texture's (airfield_cracks.ktx2, read in concrete_detail.slang), not this file's
    o.crack = 0.0f;
    // a thin brown border where the slab sinks under the grass
    float fringe = awSat(1.0f - fray / 4.5f) * inside * awSat(0.3f + (grain - 0.4f) * 3.0f);
    o.straw = fringe * (1.0f - gone);
    // silt: seven patches on the field, each lying on a joint. Else dirt only as a line at the foot of things (awWall).
    o.soil = 0.0f;
    if (noGrass <= 0.5f && awSilt(x, y, 0.9f) > 0.0f) {
        if (!border) grain = awNoise(x, y, 3.5f, 30);
        o.soil = awSilt(x, y, (awNoise(x, y, 5.0f, 77) - 0.5f) * 1.1f + (grain - 0.5f) * 0.6f) * inside * (1.0f - gone) * 0.75f;
    }
    // where grass tufts may stand: full on the ground side, falling over the slab's first 4 m, and in every joint and crack
    float g = awMax(awMax(o.straw, o.crack), awMax(gone, awSat(1.0f - s / 20.0f) * inside));
    o.grass = g * inside * awSat(1.0f - 2.5f * awHeap(x, y));   // 0 off the hard surface: the meadow there is not ours
    o.edge = s;
    o.strong = inside * 0.7f;
    o.gone = gone;
    o.old = 0.0f;
    o.tone = 1.0f;
    if (noGrass > 0.5f) {
        // weak lengthwise wear along the run; at the crossing the two runs' wear fades out over 8 m
        bool north = awAlongNorth(x, y);
        float run = north ? y : x, side = north ? x : y;
        float streak = awNoise(side * 9.0f, run, 190.0f, 71) - 0.5f;
        float fade = awSat((awMax(abs(x - 3518.0f), abs(y + 577.0f)) - 38.0f) / 45.0f);
        // long soft wheel lanes along the run, their strength changing over 30 to 120 m, and a few oil or repair spots
        float lanes = (awNoise(side, run * 0.04f, 11.0f, 72) - 0.5f) * awSat(awNoise(x, y, 260.0f, 73) * 2.0f - 0.3f);
        float oil = awSat((awNoise(x, y, 26.0f, 74) - 0.74f) * 7.0f);
        o.tone = 1.0f + (0.22f * streak + 0.22f * lanes) * fade - 0.18f * oil * fade;
        // three straight repairs, a little darker
        if ((abs(x - 3502.0f) < 17.0f && abs(y + 872.0f) < 30.0f) || (abs(x - 3040.0f) < 34.0f && abs(y + 566.0f) < 14.0f)
            || (abs(x - 3538.0f) < 15.0f && abs(y + 178.0f) < 22.0f))
            o.tone *= 0.86f;
    } else {
        // bleached pads with a few ragged dark weathering blotches
        float cloud = awNoise(x, y, 170.0f, 43);   // also the soft clouds that run across the slabs
        float blot = awSat((cloud - 0.40f) / 0.2f);
        if (blot > 0.0f) {
            if (!border) { fine2 = awNoise(x, y, 9.0f, 4); grain = awNoise(x, y, 3.5f, 30); }
            float fine = awNoise(x, y, 22.0f, 3);
            blot *= awSat((awNoise(x + (fine - 0.5f) * 20.0f, y + (fine2 - 0.5f) * 20.0f, 34.0f, 42) + (grain - 0.5f) * 0.3f - 0.66f) * 6.0f);
        }
        o.tone = (!AW_HOME ? 1.0f : y > -600.0f ? 1.04f : 0.95f) * (1.0f - 0.16f * AW_AMOUNT * blot) * (0.93f + 0.14f * cloud);   // whole pads of two ages, never slab by slab
    }
    // paving lanes 32 wu wide along the run (pads: north-south), cut into sections of uneven length, each a slightly
    // different grey (+-6 %), straight borders
    bool eastRun = noGrass > 0.5f && !awAlongNorth(x, y) && awRunwayEast(x, y);
    // borders exactly on the drawn joints (cdCracks' mapping: the runways from their middle lines, else world x), and on
    // the pads the sections end on whole slabs; the asphalt has no regular cross joint, so its lanes run unbroken
    float over_ = eastRun ? y + 577.0f : (noGrass > 0.5f && awRunwayNorth(x, y) ? x - 3518.0f : x);
    int lane = int(floor(over_ / 32.0f));
    int slabs = 3 + int(awHash(lane, 3, 172) * 5.99f);
    int section = noGrass > 0.5f ? 0 : (int(floor(y / 32.0f)) + 512 + int(awHash(lane, 5, 173) * 7.99f)) / slabs;
    float laneTone = noGrass > 0.5f ? 0.94f + 0.12f * awHash(lane, section, 174) : 0.97f + 0.06f * awHash(lane, section, 174);   // pads: half the step
    if (noGrass > 0.5f) laneTone = awMix(1.0f, laneTone, awSat((awMax(abs(x - 3518.0f), abs(y + 577.0f)) - 40.0f) / 40.0f));
    o.tone *= laneTone;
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
    o.rust = awSat((awNoise(x, y, 7.0f, 51) - 0.66f) * 5.0f) * awSat(1.0f - w / 13.0f) * AW_AMOUNT;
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
// The tree table's word: four corner bytes, 255 = right among trunks.
AW_FN float awCornerTree(uint word, float tx, float ty) {
    float a = float(word & 255u), b = float((word >> 8u) & 255u), c = float((word >> 16u) & 255u), e = float((word >> 24u) & 255u);
    return awMix(awMix(a, b, tx), awMix(c, e, tx), ty) * (1.0f / 255.0f);
}
AW_FN float awCornerWall(uint word, float tx, float ty) {
    float a = float((word >> 4u) & 15u), b = float((word >> 12u) & 15u), c = float((word >> 20u) & 15u), e = float((word >> 28u) & 15u);
    return awMix(awMix(a, b, tx), awMix(c, e, tx), ty);
}
#endif
