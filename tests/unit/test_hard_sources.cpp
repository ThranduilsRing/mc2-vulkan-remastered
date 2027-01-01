// hard sources: the decoder of what each drawer draws as hard ground (offline, header-only logic).
#include "doctest.h"
#include "hard_sources.h"
#include "cement_layers.h"
#include "texture_decode.h"
#include "GameAdapters/vegetation_hardsurface.h"
#include <cstdio>

using namespace mc2hard;

namespace {
constexpr uint32_t kValid = 0x80000000u, kTrans = 0xC0000000u, kOwn = 0x00800000u;
constexpr uint32_t cooked(uint32_t cfg) { return kTrans | ((cfg - 1u) << 24); }

// The shader's cut written out: x < 0.5 is in, x > 0.5 is out, a tie is half (not drawn, alpha > 0.5 is needed).
double cut(double x) { return x < 0.5 ? 1.0 : x > 0.5 ? 0.0 : 0.5; }
double shaderAlpha(int cfg, double u, double v) {
    switch (cfg) {
    case 15: return 1; case 8: return cut(u + v); case 4: return cut(1 - u + v);
    case 2: return cut(2 - u - v); case 1: return cut(u + 1 - v);
    case 7: return 1 - cut(u + v); case 11: return 1 - cut(1 - u + v);
    case 13: return 1 - cut(2 - u - v); case 14: return 1 - cut(u + 1 - v);
    case 12: return cut(v); case 6: return 1 - cut(u); case 3: return 1 - cut(v); case 9: return cut(u);
    case 10: return std::max(cut(u + v), cut(2 - u - v));
    case 5: return std::max(cut(1 - u + v), cut(u + 1 - v));
    }
    return 0;
}
const auto kNoAtlas = [](int, int, int) { return 0.0; };
const auto noWords = [](int, int, int) { return 0u; };
const auto noArt = [](int, int, double, double) { return 0.0; };
}  // namespace

TEST_CASE("hard sources: cooked corner codes match the shader sign and close ties") {
    int differing = 0, ties = 0, tieWrong = 0;
    for (int cfg = 1; cfg <= 15; ++cfg) {
        const auto words = [&](int, int, int) { return cooked(cfg); };
        for (int sy = 0; sy < 32; ++sy)
            for (int sx = 0; sx < 32; ++sx) {
                const double a = shaderAlpha(cfg, sampleCentre(sx), sampleCentre(sy));
                const uint8_t level = slabLevel(true, 3, 3, sx, sy, 16, words, kNoAtlas);
                if ((level >= 128) != (a > 0.5)) ++differing;
                if (a == 0.5) { ++ties; if (level != 127) ++tieWrong; }
            }
    }
    int badNonZero = 0;   // cfg 64 is no case
    for (int s = 0; s < 32; ++s) badNonZero += slabLevel(true, 3, 3, s, 31 - s, 16, [](int, int, int) { return kTrans | 0x3F000000u; }, kNoAtlas) != 0;
    std::printf("hard sources row1-2: differing=%d ties=%d tieWrong=%d invalidCfgNonZero=%d\n", differing, ties, tieWrong, badNonZero);
    CHECK(differing == 0);
    CHECK(ties > 0);
    CHECK(tieWrong == 0);
    CHECK(badNonZero == 0);
}

TEST_CASE("hard sources: the cooked code, not the neighbour rule, cuts the corner") {
    const auto words = [](int, int r, int c) { return (r == 5 && c == 5) ? cooked(8) : (kValid | 1u); };
    int differ = 0;
    for (int sy = 0; sy < 32; ++sy)
        for (int sx = 0; sx < 32; ++sx) {
            const bool cookedHard = slabLevel(true, 5, 5, sx, sy, 16, words, kNoAtlas) >= 128;
            const auto wordAt = [&](int r, int c) { return words(0, r, c); };
            const bool neighbourHard = mc2::vegetation::cementWordCoverage(5, 5, float(sampleCentre(sx)), float(sampleCentre(sy)), 0.0f, wordAt) > 0.5f;
            differ += cookedHard != neighbourHard;
        }
    std::printf("hard sources row3: differing samples=%d of 1024\n", differ);
    CHECK(differ > 0);
    CHECK(slabSource(cooked(8), false) == SlabSource::None);
    CHECK(slabLevel(false, 5, 5, 0, 0, 16, [](int, int, int) { return cooked(8); }, kNoAtlas) == 0);
}

TEST_CASE("hard sources: the contour is continuous across a border and closes where no word lies") {
    const auto ramp = [](int, int, int y) { return y * 17.0; };   // alpha by row, so a vertical border is smooth
    const auto words = [](int, int r, int c) { return r != 5 ? 0u : c == 5 ? (kTrans | kOwn | 1u) : c == 6 ? (kValid | 2u) : 0u; };
    const int left = contour16(0, 5, 5, 1.0, 0.5, 16, words, ramp), right = contour16(0, 5, 6, 0.0, 0.5, 16, words, ramp);
    CHECK(std::abs(left - right) <= 1);
    int foreign = 0;
    const auto seen = [&](int layer, int, int) { foreign += layer != 1; return 255.0; };
    const auto lone = [](int, int r, int c) { return (r == 5 && c == 5) ? (kTrans | kOwn | 1u) : 0u; };
    const int edge = contour16(0, 5, 5, 1.0, 0.5, 16, lone, seen);
    std::printf("hard sources row5-6: left=%d right=%d edgeWithNoNeighbour=%d foreignFetches=%d\n", left, right, edge, foreign);
    CHECK(foreign == 0);
    CHECK(edge == 127);   // half of 255 is a tie, and a tie is outside
}

TEST_CASE("hard sources: slab and road planes are independent") {
    const auto words = [](int plane, int, int) { return plane == 0 ? (kValid | 1u) : (kTrans | kOwn | 3u); };
    const auto art = [](int layer, int, int) { return layer == 3 ? 0.0 : 255.0; };
    CHECK(slabLevel(true, 2, 2, 10, 10, 16, words, art) == 255);
    CHECK(roadLevel(RoadSource::RoadArt, 2, 2, 10, 10, 16, words, art, noArt) == 0);
}

TEST_CASE("hard sources: a decal is read at its own size, NoImage is solid") {
    int differing = 0;
    for (int n : {64, 256}) {
        const auto art = [n](int, int, double u, double v) {
            const double px = std::clamp(u * n - 0.5, 0.0, n - 1.0), py = std::clamp(v * n - 0.5, 0.0, n - 1.0);
            return std::lround((px + py) * 0.5 * 255.0 / (n - 1));
        };
        for (int sy = 0; sy < 32; ++sy)
            for (int sx = 0; sx < 32; ++sx) {
                const bool hard = roadLevel(RoadSource::Decal, 1, 1, sx, sy, 16, noWords, kNoAtlas, art) >= 128;
                const bool sidecar = roadLevel(RoadSource::Sidecar, 1, 1, sx, sy, 16, noWords, kNoAtlas, art) >= 128;
                const bool ref = art(1, 1, sampleCentre(sx), sampleCentre(sy)) >= 128;
                differing += (hard != ref) + (sidecar != ref);
            }
    }
    std::printf("hard sources row8: differing=%d\n", differing);
    CHECK(differing == 0);
    CHECK(roadLevel(RoadSource::NoImage, 1, 1, 0, 0, 16, noWords, kNoAtlas, noArt) == 255);
}

TEST_CASE("hard sources: the 16 level halves each layer alone, rounding at every level") {
    CHECK(cementLodSide(48) == 24);
    const int side = 128, grid = 2, tile = 64;
    std::vector<uint8_t> atlas(size_t(side) * side * 4);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) atlas[(size_t(y) * side + x) * 4 + 3] = uint8_t(((uint32_t(x) * 2654435761u ^ uint32_t(y) * 40503u) * 2246822519u) >> 24);
    const auto layers = mc2terrain::cementAtlasToLayers(atlas.data(), side, grid, 4);
    const std::vector<uint8_t> layer3(layers.begin() + size_t(3) * tile * tile * 4, layers.begin() + size_t(4) * tile * tile * 4);
    const auto level = halveToLevel(layer3, tile, mc2tex::boxDownsampleRgba8);
    const int ls = cementLodSide(tile);
    REQUIRE(level.size() == size_t(ls) * ls * 4);
    int wrongStep = 0, sameAsSingle = 0;
    for (int y = 0; y < ls; ++y)
        for (int x = 0; x < ls; ++x) {
            const auto a = [&](int px, int py) { return unsigned(layer3[(size_t(py) * tile + px) * 4 + 3]); };
            const auto half = [&](int hx, int hy) { return (a(2 * hx, 2 * hy) + a(2 * hx + 1, 2 * hy) + a(2 * hx, 2 * hy + 1) + a(2 * hx + 1, 2 * hy + 1) + 2) / 4; };
            unsigned step[4];   // the same two levels by hand: halve 2x2 cells of the first halving
            for (int i = 0; i < 4; ++i) step[i] = half(2 * x + (i & 1), 2 * y + (i >> 1));
            const unsigned repeated = (step[0] + step[1] + step[2] + step[3] + 2) / 4;
            unsigned sum = 0;
            for (int i = 0; i < 16; ++i) sum += a(4 * x + (i & 3), 4 * y + (i >> 2));
            wrongStep += level[(size_t(y) * ls + x) * 4 + 3] != repeated;
            sameAsSingle += repeated == (sum + 8) / 16;
        }
    std::printf("hard sources row step8: side=%d wrongVsRepeated=%d texels=%d sameAsSingleReduction=%d\n", ls, wrongStep, ls * ls, sameAsSingle);
    CHECK(wrongStep == 0);
    CHECK(sameAsSingle < ls * ls);
}
