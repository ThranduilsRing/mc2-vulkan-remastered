// What each drawer draws as hard ground, plane by plane, read from the same words and art the drawers read.
// Pure and std only: every reader is a template over fetches, so the doctest tier covers it without the engine.
#ifndef MC2_HARD_SOURCES_H
#define MC2_HARD_SOURCES_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mc2hard {

// Slab plane = the ground shader's cement word; road plane = the second word plane (roads cooked into it).
enum class SlabSource : uint8_t { None = 0, Pure = 1, CookedCorner = 2, OwnAlpha = 3 };
enum class RoadSource : uint8_t { None = 0, RoadArt = 1, Decal = 2, Sidecar = 3, NoImage = 4 };

// Hard ground is a slab level >= 128, or a road level >= 128 on a tile whose kind is not Soft. Soft roads (dirt,
// rough) are not hard by default: a reader that wants them sets this and keeps the same >= 128 rule.
constexpr bool kSoftRoadIsHard = false;

// The 16 level of the cement art, as the ground shader samples it (concreteSample picks
// lod = max(int(log2(tileSide / 16)), 0) and side = max(tileSide >> lod, 1)): cementAtlasToLayers cuts the RGBA8
// atlas into one layer per cell, then the residency worker halves EACH layer alone with boxDownsampleRgba8 (every
// channel (a + b + c + d + 2) / 4, edge clamped), once per level, so rounding accumulates level by level and a
// single 4x4 reduction is not the same bytes. atlas16 is only a fetch of that level's alpha; filling it is
// halveToLevel below with the engine's halver.
inline int cementLod(int tileSide) {
    int lod = 0;
    while (tileSide >= (16 << (lod + 1))) ++lod;
    return lod;
}
inline int cementLodSide(int tileSide) { return std::max(tileSide >> cementLod(tileSide), 1); }

// One layer's RGBA8 halved cementLod(tileSide) times; `halve(pixels, w, h)` is mc2tex::boxDownsampleRgba8.
template <class Halve>
std::vector<uint8_t> halveToLevel(std::vector<uint8_t> layer, int tileSide, Halve halve) {
    int w = tileSide;
    for (int i = cementLod(tileSide); i > 0 && !layer.empty(); --i) {
        layer = halve(layer, static_cast<uint32_t>(w), static_cast<uint32_t>(w));
        w = std::max(w / 2, 1);
    }
    return layer;
}

inline SlabSource slabSource(uint32_t word, bool transitionMaskOn) {
    if (!(word & 0x80000000u)) return SlabSource::None;
    if (!(word & 0x40000000u)) return SlabSource::Pure;
    if (word & 0x00800000u) return SlabSource::OwnAlpha;
    return transitionMaskOn ? SlabSource::CookedCorner : SlabSource::None;
}

// The drawn edge is the 0.5 level and the drawer needs alpha > 0.5, so a tie is outside: exactly 0.5 is 127.
inline uint8_t levelOfAlpha(double alpha) {
    if (alpha == 0.5) return 127;
    return static_cast<uint8_t>(std::lround(255.0 * std::clamp(alpha, 0.0, 1.0)));
}

// The shader's cCutLt(x, w) with its screen-space width replaced by one 16th of a tile.
inline double cutRamp(double x) { return std::clamp(0.5 + (0.5 - x) * 16.0, 0.0, 1.0); }

// baked.frag cfg cases; a cfg outside them draws nothing.
inline double cornerAlpha(int cfg, double u, double v) {
    const auto c = cutRamp;
    switch (cfg) {
    case 15: return 1.0;
    case 8: return c(u + v);
    case 4: return c((1 - u) + v);
    case 2: return c((1 - u) + (1 - v));
    case 1: return c(u + (1 - v));
    case 7: return 1 - c(u + v);
    case 11: return 1 - c((1 - u) + v);
    case 13: return 1 - c((1 - u) + (1 - v));
    case 14: return 1 - c(u + (1 - v));
    case 12: return c(v);
    case 6: return 1 - c(u);
    case 3: return 1 - c(v);
    case 9: return c(u);
    case 10: return std::max(c(u + v), c((1 - u) + (1 - v)));
    case 5: return std::max(c((1 - u) + v), c(u + (1 - v)));
    default: return 0.0;
    }
}

// concreteSample's alpha before its smoothstep: bilinear over four taps of the level-`side` art, a tap past the
// tile belonging to the neighbour (its word on this plane; no word means 0, so the edge closes at the border).
// wordAt(plane, row, col) is 0 off the map; atlas16(layer, x, y) is that layer's alpha byte, x and y in 0..side-1.
template <class WordAt, class Atlas16>
uint8_t contour16(int plane, int row, int col, double u, double v, int side, WordAt wordAt, Atlas16 atlas16) {
    const double px = u * side - 0.5, py = v * side - 0.5;
    const int tx = static_cast<int>(std::floor(px)), ty = static_cast<int>(std::floor(py));
    const double fx = px - tx, fy = py - ty;
    const auto tap = [&](int x, int y) -> double {
        const int ox = static_cast<int>(std::floor(static_cast<double>(x) / side));
        const int oy = static_cast<int>(std::floor(static_cast<double>(y) / side));
        const uint32_t word = wordAt(plane, row + oy, col + ox);
        if (!(word & 0x80000000u)) return 0.0;
        return atlas16(static_cast<int>(word & 0xffffu), x - ox * side, y - oy * side);
    };
    const double a = tap(tx, ty), b = tap(tx + 1, ty), c = tap(tx, ty + 1), d = tap(tx + 1, ty + 1);
    const double mask = (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
    return levelOfAlpha(mask / 255.0);
}

// Sample (sx, sy) of the 32 x 32 grid over one tile.
inline double sampleCentre(int s) { return (s + 0.5) / 32.0; }

template <class WordAt, class Atlas16>
uint8_t slabLevel(bool transitionMaskOn, int row, int col, int sx, int sy, int side, WordAt wordAt, Atlas16 atlas16) {
    const uint32_t word = wordAt(0, row, col);
    switch (slabSource(word, transitionMaskOn)) {
    case SlabSource::Pure: return 255;
    case SlabSource::CookedCorner:
        return levelOfAlpha(cornerAlpha(static_cast<int>((word >> 24) & 63u) + 1, sampleCentre(sx), sampleCentre(sy)));
    case SlabSource::OwnAlpha: return contour16(0, row, col, sampleCentre(sx), sampleCentre(sy), side, wordAt, atlas16);
    default: return 0;
    }
}

// art(row, col, u, v) is the bilinear alpha byte of the tile's own overlay art at its own size. The overlay pass
// keeps an inclusive threshold (alpha >= 128 is drawn), so these levels are not shifted.
template <class WordAt, class Atlas16, class Art>
uint8_t roadLevel(RoadSource source, int row, int col, int sx, int sy, int side, WordAt wordAt, Atlas16 atlas16, Art art) {
    const double u = sampleCentre(sx), v = sampleCentre(sy);
    switch (source) {
    case RoadSource::RoadArt: return contour16(1, row, col, u, v, side, wordAt, atlas16);
    case RoadSource::Decal:
    case RoadSource::Sidecar: return static_cast<uint8_t>(art(row, col, u, v));
    case RoadSource::NoImage: return 255;
    default: return 0;
    }
}

}  // namespace mc2hard

#endif
