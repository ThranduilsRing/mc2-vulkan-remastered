// WATER-REAL-WAVES 1084: the wind waves of shore variety 5 (shaders/vulkan/include/water_wave_tile.slang). Compiles the shader's own code: a tile closes without
// a seam, each wave has the speed of its length, the strength per size is the one asked for, and no single shift explains the pattern a moment later.
// The three finest levels come from a transform (water_wave_fft.comp.slang): the last test lays it out the way the shader does and holds it to the direct sum.
#include "doctest.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <set>
#include <utility>
#include <vector>

namespace wavetile {
using uint = uint32_t;
struct float2 { float x = 0, y = 0; float2() = default; float2(float a, float b) : x(a), y(b) {} };
struct float4 { float x, y, z, w; };
inline float2 operator+(float2 a, float b) { return {a.x + b, a.y + b}; }
inline float2 operator*(float2 a, float b) { return {a.x * b, a.y * b}; }
inline float2 operator+(float2 a, float2 b) { return {a.x + b.x, a.y + b.y}; }
inline float2 operator-(float2 a, float2 b) { return {a.x - b.x, a.y - b.y}; }
inline float2 floor(float2 a) { return {std::floor(a.x), std::floor(a.y)}; }
inline float dot(float2 a, float2 b) { return a.x * b.x + a.y * b.y; }
inline float length(float2 a) { return std::sqrt(dot(a, a)); }
inline float frac(float x) { return x - std::floor(x); }
inline float sqrt(float x) { return std::sqrt(x); }
inline float exp(float x) { return std::exp(x); }
inline float exp2(float x) { return std::exp2(x); }
inline float log2(float x) { return std::log2(x); }
inline float cos(float x) { return std::cos(x); }
inline float sin(float x) { return std::sin(x); }
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4244 4305)   // double literals into float: the shader has no suffixes
#endif
#include "../../shaders/vulkan/include/water_wave_tile.slang"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
inline double variance(const TileWave& w) { return 0.5 * dot(w.slope, w.slope); }
inline double wuLength(int layer, const TileWave& w) { return WT_TILE[layer].x / length(w.turns); }
// Octaves above the tile's shortest wave that wave i was asked for; the last WT_LONG of the largest tile share one octave more.
inline double octaveOf(int layer, int i) {
    const int most = WT_COUNT[layer] - (layer == 2 ? WT_LONG : 0);
    return i < most ? WT_TILE[layer].z * (i + 0.5) / most : WT_TILE[layer].z + (i - most + 0.5) / WT_LONG;
}
}  // namespace wavetile

TEST_CASE("WaterWaves/tile: a tile closes without a seam and holds no wave twice") {
    using namespace wavetile;
    float seam = 0;
    for (int layer = 0; layer < WT_LAYERS; ++layer) {
        std::set<std::pair<float, float>> seen;
        REQUIRE(WT_COUNT[layer] <= WT_WAVES);
        for (int i = 0; i < WT_COUNT[layer]; ++i) {
            const TileWave w = wtWave(layer, i, 1);
            CHECK(w.turns.x == std::floor(w.turns.x)); CHECK(w.turns.y == std::floor(w.turns.y));
            CHECK(seen.insert({w.turns.x, w.turns.y}).second);
            CHECK(length(w.turns) < 0.25f * WT_SIZE);   // four texels to the shortest wave
            // Whole turns: at most half a turn off along each axis, which is little against the many turns of all but the longest waves.
            const double asked = WT_TILE[layer].x / (WT_TILE[layer].y * std::exp2(octaveOf(layer, i)));
            CHECK(std::fabs(length(w.turns) - asked) < 0.7072);
        }
        for (int k = 0; k < 64; ++k) {   // the last texel before the edge and the first behind it
            const float v = static_cast<float>(k) / 64.0f;
            float2 a, b, c, d;
            for (int i = 0; i < WT_COUNT[layer]; ++i) {
                const TileWave w = wtWave(layer, i, 0);
                const auto add = [&](float2& s, float2 at) { const float2 q = wtSlope(w, at, 7.3f); s = {s.x + q.x, s.y + q.y}; };
                add(a, {0.0f, v}); add(b, {1.0f, v}); add(c, {v, 0.0f}); add(d, {v, 1.0f});
            }
            seam = std::max({seam, std::fabs(a.x - b.x), std::fabs(a.y - b.y), std::fabs(c.x - d.x), std::fabs(c.y - d.y)});
        }
    }
    CAPTURE(seam);
    CHECK(seam < 1.0e-4f);
}

TEST_CASE("WaterWaves/speed: every wave runs at the speed of deep water for its length") {
    using namespace wavetile;
    for (int layer = 0; layer < WT_LAYERS; ++layer)
        for (int i = 0; i < WT_COUNT[layer]; ++i) {
            const TileWave w = wtWave(layer, i, 0);
            const double len = wuLength(layer, w), speed = w.rate * len;   // wu/s
            CHECK(speed == doctest::Approx(std::sqrt(WT_G * len / 6.283185307)).epsilon(0.001));
            // Two seconds later the same slope stands that far on along the wave's own way.
            const float n = length(w.turns), go = static_cast<float>(2.0 * speed) / WT_TILE[layer].x;
            const float2 at{0.31f, 0.62f}, on{at.x + go * w.turns.x / n, at.y + go * w.turns.y / n};
            const float2 now = wtSlope(w, at, 11.0f), then = wtSlope(w, on, 13.0f);
            CHECK(std::fabs(now.x - then.x) + std::fabs(now.y - then.y) < 0.004f * length(w.slope) + 1.0e-6f);
        }
}

TEST_CASE("WaterWaves/strength: each size of wave has the slope it was asked for, about the same along both axes") {
    using namespace wavetile;
    // Both axes together, per octave from 0.375 wu up, measured on the two ripples the tiles replaced (every map, atoll sea). Left out on purpose:
    // the first had 0.00133 more under 0.375 wu, 11 % of its sum.
    const double before[2][8] = {{0.00270, 0.00386, 0.00225, 0.00128, 0.00055, 0.00013, 0.00002, 0.0}, {0.00003, 0.00064, 0.00256, 0.00326, 0.00250, 0.00184, 0.00110, 0.00012}};
    for (int row = 0; row < 2; ++row) {
        std::array<double, 8> got{};
        double x = 0, y = 0;
        for (int layer = 0; layer < WT_LAYERS; ++layer) {
            const float lo = std::log2(WT_TILE[layer].y / 0.375f), turn = WT_TILE[layer].w;
            for (int i = 0; i < WT_COUNT[layer]; ++i) {
                const TileWave w = wtWave(layer, i, row);
                const size_t o = static_cast<size_t>(lo + octaveOf(layer, i));
                got[o] += variance(w);
                const float sx = std::cos(turn) * w.slope.x - std::sin(turn) * w.slope.y, sy = std::sin(turn) * w.slope.x + std::cos(turn) * w.slope.y;
                x += 0.5 * sx * sx; y += 0.5 * sy * sy;
            }
        }
        for (size_t o = 0; o < 8; ++o) {
            CAPTURE(row);
            CAPTURE(o);
            CAPTURE(got[o]);
            CHECK(got[o] == doctest::Approx(WT_VAR[row * 8 + static_cast<int>(o)] * (o == 0 ? 0.585 : 1.0)).epsilon(0.02));
            CHECK(std::fabs(got[o] - before[row][o]) <= 0.1 * before[row][o] + 2.0e-6);
        }
        CAPTURE(x / y);
        CHECK(x / y < 1.25);
        CHECK(y / x < 1.25);
    }
}

TEST_CASE("WaterWaves/life: a moment later no single shift of a tile shows more than a third of the old pattern") {
    using namespace wavetile;
    // The share explained by the best shift: the square of the highest correlation. The map this replaced slid unchanged: its share is 1.
    for (int row = 0; row < 2; ++row)
        for (int layer = row; layer < WT_LAYERS; ++layer)   // the finest tile of the atoll sea holds 5 % of its slope: looked at in row 0
            for (const float later : {1.0f, 3.0f}) {
                std::vector<TileWave> w; double all = 0, best = 0;
                for (int i = 0; i < WT_COUNT[layer]; ++i) { w.push_back(wtWave(layer, i, row)); all += variance(w.back()); }
                const int n = 360;
                for (int v = 0; v < n; ++v)
                    for (int u = 0; u < n; ++u) {
                        double c = 0;
                        for (const TileWave& q : w) c += variance(q) * std::cos(6.2831853f * (q.turns.x * static_cast<float>(u) / n + q.turns.y * static_cast<float>(v) / n - q.rate * later));
                        best = std::max(best, c / all);
                    }
                CAPTURE(row);
                CAPTURE(layer);
                CAPTURE(later);
                CAPTURE(best * best);
                CHECK(best * best < 0.34);
            }
}

TEST_CASE("WaterWaves/grid: the far sea, where only the longer waves of the largest tile show, looks like itself nowhere near by") {
    using namespace wavetile;
    // Pixels of 2.6 wu, read 2.2 times wider. With 64 waves in the tile the likeness was 0.41 and the game showed a woven grid.
    std::vector<std::pair<float2, double>> w; double all = 0, best = 0;
    for (int i = 0; i < WT_COUNT[2]; ++i) {
        const TileWave q = wtWave(2, i, 1);
        const double n = 2.2 * 2.6 * length(q.turns) / WT_TILE[2].x, v = variance(q) * std::exp(-8.0 * n * n);
        w.push_back({q.turns, v}); all += v;
    }
    for (float y = 0; y < 295; y += 2)
        for (float x = -294; x < 295; x += 2) {
            const float r = std::hypot(x, y);
            if (r < 30 || r > 295) continue;
            double c = 0;
            for (const auto& [k, v] : w) c += v * std::cos(6.2831853f * (k.x * x + k.y * y) / WT_TILE[2].x);
            best = std::max(best, c / all);
        }
    CAPTURE(best);
    CHECK(best < 0.24);
}

TEST_CASE("WaterWaves/levels: a smaller level keeps no wave it cannot hold, the finest keeps all") {
    using namespace wavetile;
    for (int layer = 0; layer < WT_LAYERS; ++layer)
        for (int i = 0; i < WT_COUNT[layer]; ++i) {
            const TileWave w = wtWave(layer, i, 0);
            CHECK(wtKeep(w.turns, WT_SIZE) == 1.0f);
            for (int size = WT_SIZE / 2; size; size /= 2) {
                const float k = wtKeep(w.turns, size), n = length(w.turns) / static_cast<float>(size);   // n = waves per texel, 0.5 = two texels to a wave
                if (n > 0.5f) CHECK(k < 0.37f);
                if (n > 1.0f) CHECK(k < 0.02f);
                if (n < 0.1f) CHECK(k > 0.96f);
            }
        }
}

TEST_CASE("WaterWaves/fft: the transform of the three finest levels equals the direct sum, both rows, two times") {
    using namespace wavetile;
    // The same steps as water_wave_fft.comp.slang: waves into their cells (two in a cell add), rows over x, columns over y, one complex signal x + i y.
    const auto fft = [](std::vector<float2>& v) {
        const int size = static_cast<int>(v.size());
        int bits = 0; while ((1 << bits) < size) ++bits;
        std::vector<float2> in = v;
        for (int c = 0; c < size; ++c) v[wtRev(c, bits)] = in[c];
        for (int lg = 0, hf = 1; hf < size; ++lg, hf *= 2)
            for (int b = 0; b < size / 2; ++b) {
                const int lo = wtLo(b, lg);
                const float2 u = v[lo], t = wtMul(wtTwiddle(b, lg), v[lo + hf]);
                v[lo] = u + t; v[lo + hf] = u - t;
            }
    };
    for (int row = 0; row < 2; ++row)
        for (const float time : {0.0f, 7.3f})
            for (int layer = 0; layer < WT_LAYERS; ++layer) {
                std::vector<TileWave> w;
                for (int i = 0; i < WT_COUNT[layer]; ++i) w.push_back(wtWave(layer, i, row));
                for (int size = WT_SIZE; size >= 128; size /= 2) {
                    std::vector<std::vector<float2>> spec(size);
                    for (const TileWave& q : w)
                        for (int m = 0; m < 2; ++m) {
                            const WtTerm t = wtTerm(q, time, size, m);
                            if (spec[t.row].empty()) spec[t.row].assign(size, float2());
                            spec[t.row][t.col] = spec[t.row][t.col] + t.coef;
                        }
                    std::vector<float2> img(static_cast<size_t>(size) * size);
                    for (int r = 0; r < size; ++r)
                        if (!spec[r].empty()) { fft(spec[r]); std::copy(spec[r].begin(), spec[r].end(), img.begin() + static_cast<size_t>(r) * size); }
                    std::vector<float2> col(size);
                    for (int x = 0; x < size; ++x) {
                        for (int y = 0; y < size; ++y) col[y] = img[static_cast<size_t>(y) * size + x];
                        fft(col);
                        for (int y = 0; y < size; ++y) img[static_cast<size_t>(y) * size + x] = col[y];
                    }
                    // Every texel at 256 and 128, every 2nd and 3rd at 512 (the direct sum costs 264 cosines a texel).
                    const int sx = size == WT_SIZE ? 3 : 1, sy = size == WT_SIZE ? 2 : 1;
                    double worst = 0, sum = 0; size_t n = 0;
                    for (int y = 0; y < size; y += sy)
                        for (int x = 0; x < size; x += sx) {
                            const float2 at{(static_cast<float>(x) + 0.5f) / size, (static_cast<float>(y) + 0.5f) / size};
                            float2 d;
                            for (const TileWave& q : w) d = d + wtAt(q.turns, q.slope * wtKeep(q.turns, size), wtPhase(q, time), at);
                            const float2 f = img[static_cast<size_t>(y) * size + x];
                            worst = std::max({worst, static_cast<double>(std::fabs(f.x - d.x)), static_cast<double>(std::fabs(f.y - d.y))});
                            sum += dot(d, d); ++n;
                        }
                    const double rms = std::sqrt(sum / static_cast<double>(n));
                    CAPTURE(row); CAPTURE(time); CAPTURE(layer); CAPTURE(size); CAPTURE(worst); CAPTURE(rms);
                    CHECK(worst <= 0.005 * rms);
                }
            }
}
