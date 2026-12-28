// Wind waves of shore variety 5 (owner 12-22 20:28: a real sea is a sum of waves with their own speeds, not one picture that slides). Three square tiles, 64
// to 256 waves each. Every wave goes a whole number of times across its tile, so the tile closes without a seam, and moves at the speed of a deep-water wave of its
// length (turns per second grow with the root of the wave number), so crests meet, pass through each other and the pattern never comes back.
// water_wave_field.comp.slang adds them up once per frame; the water reads the tiles with waterWindWaves(). Slopes only, nothing here draws a crest.
// tests/unit/test_water_wave_field.cpp compiles this file.
#ifndef MC2_WATER_WAVE_TILE_SLANG
#define MC2_WATER_WAVE_TILE_SLANG

static const int   WT_LAYERS = 3, WT_WAVES = 264, WT_SIZE = 512, WT_MIPS = 10;   // WT_WAVES: the most a tile holds
// Waves per tile, and two odd steps that deal out the directions. From far away only the longer waves of the largest tile show: with 64 in it the
// open sea looked like a woven grid. Its last WT_LONG waves are one octave of their own, longer than the rest (48 to 96 wu, very weak).
static const int   WT_LONG = 8, WT_COUNT[3] = { 64, 128, 264 },WT_STEP[3] = { 37, 75, 157 }, WT_STEP2[3] = { 23, 47, 99 };
static const float WT_G = 30.0;                       // wu/s^2, as WAVE_G in water_geom.frag
static const float WT_WIND = 1.1999;                  // angle of the wind (AT_DIR)
// Side of the tile (wu; no common multiple), shortest wave (wu), octaves of length it holds (without WT_LONG), turn of its axes (rad).
static const float4 WT_TILE[3] = { float4(59.0, 0.5, 1.5849625, 0.3), float4(181.0, 1.5, 2.0, 1.1), float4(743.0, 6.0, 3.0, 2.0) };
// Slope variance (both axes together) per octave of wave length, from 0.375 wu up: row 0 = every map (the strength of the ripple map it replaced),
// row 1 = the atoll sea (the four ripple sizes the owner approved, 12-22). The first tile begins at 0.5 wu and fills 0.585 of the first octave: the
// value is what that octave had, divided by 0.585.
static const float WT_VAR[16] = { 0.00462, 0.00386, 0.00225, 0.00128, 0.00055, 0.00013, 0.00002, 0.0,
                                  0.00005, 0.00064, 0.00255, 0.00329, 0.00250, 0.00187, 0.00112, 0.00012 };
// Left out: the ripple map of row 0 also had waves under 0.375 wu (8 cm), 0.00133 or 11 % of its variance. Only the closest zoom could show them.

struct TileWave {
    float2 turns;     // whole waves across the tile, along its two axes
    float2 slope;     // steepest slope, in the tile's axes
    float  start;     // phase at time 0, in turns
    float  rate;      // turns per second
};
float wtHash(uint h) { h ^= h >> 15u; h *= 2246822519u; h ^= h >> 13u; h *= 3266489917u; h ^= h >> 16u; return float(h >> 8u) / 16777216.0; }

TileWave wtWave(int layer, int i, int row) {
    const float4 tile = WT_TILE[layer];
    const uint seed = uint(i) * 1597334677u ^ uint(layer + 1) * 3812015801u;
    // Lengths even in the logarithm. Directions even over 85 degrees to each side of the wind, in an order that has nothing to do with the length;
    // every fourth wave comes from anywhere. Fewer directions draw long parallel lines.
    const int most = layer == 2 ? WT_COUNT[2] - WT_LONG : WT_COUNT[layer], k = i < most ? i : i - most, count = i < most ? most : WT_LONG;
    const float span = i < most ? tile.z : 1.0;       // octaves these waves share
    const float len = tile.y * exp2(span * (float(k) + 0.5) / float(count) + (i < most ? 0.0 : tile.z));
    float turn = WT_WIND + 1.4923 * (2.0 * (float(k * WT_STEP[layer] % count) + wtHash(seed)) / float(count) - 1.0);
    if (i % 4 == 3) turn = WT_WIND + 6.2831853 * (float(k * WT_STEP2[layer] % count) + wtHash(seed)) / float(count);
    TileWave w;
    w.turns = floor(float2(cos(turn - tile.w), sin(turn - tile.w)) * (tile.x / len) + 0.5);
    const float n = length(w.turns);
    // Each octave of the tile gets its variance in equal parts: slope^2 / 2 per wave.
    w.slope = w.turns * (sqrt(2.0 * WT_VAR[row * 8 +int(log2(len / 0.375))] * span / float(count)) / n);
    w.start = wtHash(seed + 77u);
    w.rate  = sqrt(WT_G * n / (6.2831853 * tile.x));   // sqrt(g k) / 2 pi with k = 2 pi n / tile
    return w;
}
// How much of a wave is left at a mip level: 1 in the finest, about a third where a wave is two texels long. The rest goes into the width of the glint.
float wtKeep(float2 turns, int size) { return size >= WT_SIZE ? 1.0 : exp(-4.0 * dot(turns, turns) / (float(size) * float(size))); }
// One wave at a place of the tile (0..1 along each axis); phase = where it stands at this time, in turns.
float wtPhase(TileWave w, float time) { return w.start - frac(w.rate * time); }
float2 wtAt(float2 turns, float2 slope, float phase, float2 at) { return slope * cos(6.2831853 * (frac(dot(turns, at)) + phase)); }
float2 wtSlope(TileWave w, float2 at, float time) { return wtAt(w.turns, w.slope, wtPhase(w, time), at); }

// The finest levels as an inverse discrete Fourier transform (water_wave_fft.comp.slang). Both slopes ride in one complex signal sx + i sy. A wave of whole
// turns (tx, ty), real amplitudes (sx, sy) and phase theta, taken at the texel centre (p + 0.5) / size, is
//   (sx + i sy) / 2 * e^(2 pi i q) * e^(2 pi i (tx px + ty py) / size)  +  (sx + i sy) / 2 * e^(-2 pi i q) * e^(-2 pi i (tx px + ty py) / size)
// with q = theta + (tx + ty) / (2 size): the half texel is a phase. A wave above half the size lands in the cell its turns fold to, as a point sample does.
struct WtTerm { int col; int row; float2 coef; };
float2 wtMul(float2 a, float2 b) { return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
int wtWrap(int t, int size) { return ((t % size) + size) % size; }
// mirror 0 = the wave's own cell, 1 = the opposite one.
WtTerm wtTerm(TileWave w, float time, int size, int mirror) {
    const float a = 6.2831853 * frac(wtPhase(w, time) + 0.5 * (w.turns.x + w.turns.y) / float(size));
    const float2 e = float2(cos(a), mirror == 0 ? sin(a) : -sin(a));
    const int sg = mirror == 0 ? 1 : -1;
    WtTerm t;
    t.col = wtWrap(sg * int(w.turns.x), size);
    t.row = wtWrap(sg * int(w.turns.y), size);
    t.coef = wtMul(e, w.slope) * (0.5 * wtKeep(w.turns, size));
    return t;
}
// Radix-2 in place: cell c is loaded at wtRev(c, bits). In the stage lg = 0, 1 .. (hf = 1 << lg = 1, 2 .. size / 2), butterfly b (0 .. size / 2 - 1) joins lo and lo + hf:
// lo = u + t v, hi = u - t v, t = wtTwiddle. The result stands in natural order.
int wtRev(int i, int bits) { int r = 0; for (int b = 0; b < bits; ++b) r = (r << 1) | ((i >> b) & 1); return r; }
int wtLo(int b, int lg) { return ((b >> lg) << (lg + 1)) | (b & ((1 << lg) - 1)); }
float2 wtTwiddle(int b, int lg) { const int h = 1 << lg; const float a = 3.14159265 * float(b & (h - 1)) / float(h); return float2(cos(a), sin(a)); }
#endif
