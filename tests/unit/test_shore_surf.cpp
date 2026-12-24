// WATER-SHORE-REDO 958 (shore variety 5): the per-wave envelopes of shore_surf.slang are continuous. A wave ends at u = 1 where the next one
// begins at u = 0; an envelope that differs there jumps on screen every 7.3 s. This compiles the shader's own code, not a copy of it.
#include "doctest.h"
#include "../../shaders/include/water_reactive.hglsl"   // gs_noise2, gs_hash
#include "../../RenderCore/water_reactive.h"
#include "../../RenderCore/surf_shore.h"
#include "../../mclib/stone_base.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <numeric>
#include <vector>

namespace shoresurf {
// As much of Slang as shore_surf.slang uses. Plain float overloads: the shader mixes float variables with untyped literals.
struct float2 {
    float x = 0, y = 0;
    float2() = default;
    explicit float2(float s) : x(s), y(s) {}
    float2(float a, float b) : x(a), y(b) {}
};
inline float2 operator+(float2 a, float2 b) { return {a.x + b.x, a.y + b.y}; }
inline float2 operator+(float2 a, float b) { return {a.x + b, a.y + b}; }
inline float2 operator*(float2 a, float b) { return {a.x * b, a.y * b}; }
inline float2 operator*(float a, float2 b) { return b * a; }
inline float2 operator/(float2 a, float b) { return {a.x / b, a.y / b}; }
inline float2 operator-(float2 a) { return {-a.x, -a.y}; }
inline float2 operator-(float2 a, float2 b) { return {a.x - b.x, a.y - b.y}; }
inline float2& operator+=(float2& a, float2 b) { return a = a + b; }
inline float dot(float2 a, float2 b) { return a.x * b.x + a.y * b.y; }
inline float length(float2 a) { return std::sqrt(dot(a, a)); }
inline float2 normalize(float2 a) { return a / length(a); }
inline float exp(float x) { return std::exp(x); }
inline float sin(float x) { return std::sin(x); }
inline float cos(float x) { return std::cos(x); }
inline float abs(float x) { return std::fabs(x); }
inline float floor(float x) { return std::floor(x); }
inline float2 floor(float2 a) { return {std::floor(a.x), std::floor(a.y)}; }
inline float max(float a, float b) { return std::fmax(a, b); }
constexpr float min(float a, float b) { return b < a ? b : a; }
inline float saturate(float x) { return min(max(x, 0.0f), 1.0f); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothstep(float a, float b, float x) { const float t = saturate((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
inline float gs_noise2(float2 p) { return mc2::waterreactive::gs_noise2(glm::vec2(p.x, p.y)); }
inline float gs_hash(float2 p) { return mc2::waterreactive::gs_hash(glm::vec2(p.x, p.y)); }
using uint = uint32_t;
inline float sqrt(float x) { return std::sqrt(x); }
inline float2 frac(float2 a) { return {a.x - std::floor(a.x), a.y - std::floor(a.y)}; }
inline float2 operator*(float2 a, float2 b) { return {a.x * b.x, a.y * b.y}; }
inline float2& operator-=(float2& a, float2 b) { return a = a - b; }
inline float2 operator-(float2 a, float b) { return {a.x - b, a.y - b}; }
inline float2 operator-(float a, float2 b) { return {a - b.x, a - b.y}; }
struct int2 {
    int x, y;
    int2(int a, int b) : x(a), y(b) {}
    explicit int2(int v) : x(v), y(v) {}
    explicit int2(float2 a) : x(static_cast<int>(a.x)), y(static_cast<int>(a.y)) {}
};
inline int2 operator+(int2 a, int2 b) { return {a.x + b.x, a.y + b.y}; }
struct float3 {
    float2 xy;
    float z = 0;
    float3() = default;
    float3(float a, float b, float c) : xy(a, b), z(c) {}
};
struct float4 {
    union { float2 xy; struct { float x, y; }; };
    float z = 0, w = 0;
    float4() : xy() {}
    explicit float4(float s) : xy(s), z(s), w(s) {}
    float4(float a, float b, float c, float d) : xy(a, b), z(c), w(d) {}
    float operator[](int i) const { return i == 0 ? xy.x : i == 1 ? xy.y : i == 2 ? z : w; }
};
inline float4 lerp(float4 a, float4 b, float t) { return {lerp(a.x, b.x, t), lerp(a.y, b.y, t), lerp(a.z, b.z, t), lerp(a.w, b.w, t)}; }
inline int2 min(int2 a, int2 b) { return {std::min(a.x, b.x), std::min(a.y, b.y)}; }
// The foam lace: any smooth picture that repeats does, the checks compare both sides of the waterline and neighbouring moments.
struct Lace {
    float r = 0;
    Lace SampleGrad(float2 uv, float2, float2) const {
        const float a = 6.2831853f;
        return {0.22f + 0.13f * std::sin(a * 3.0f * uv.x) * std::cos(a * 2.0f * uv.y) + 0.09f * std::sin(a * (5.0f * uv.x + 4.0f * uv.y))};
    }
} foamLace;
// A coast made of the real thing (RenderCore/surf_shore.h): a beach that faces south and curves, a sand head, a notch, and a hollow behind the beach.
constexpr int kSide = 257;
constexpr float kHalf = 4096.0f;
float coastHeight(float x, float y) {
    const float line = 350.0f * std::sin(x / 1100.0f) + 60.0f * std::sin(x / 90.0f) + (std::fabs(x - 900.0f) < 70.0f ? 160.0f : 0.0f);
    const float hollow = 5.0f * std::exp(-((x + 600.0f) * (x + 600.0f) + (y - line + -190.0f) * (y - line - 190.0f)) / 4000.0f);
    return std::clamp(0.05f * (y - line), -60.0f, 40.0f) - hollow;   // 1 wu up every 20 wu inland
}
const std::vector<float>& shorePlane() {   // as ssShore reads it: five planes and the framed one, then four floats per vertex
    static const std::vector<float> plane = [] {
        std::vector<float> h(static_cast<size_t>(kSide) * kSide);
        for (int j = 0; j < kSide; ++j)
            for (int i = 0; i < kSide; ++i) h[static_cast<size_t>(j) * kSide + i] = coastHeight(static_cast<float>(i) * 32.0f - kHalf, kHalf - static_cast<float>(j) * 32.0f);
        const auto shore = mc2::surfshore::build(h, kSide, 0.0f, kHalf);
        std::vector<float> p(static_cast<size_t>(5) * kSide * kSide + static_cast<size_t>(kSide + 2) * (kSide + 2) + shore.size() * 4);
        std::memcpy(p.data() + p.size() - shore.size() * 4, shore.data(), shore.size() * sizeof(shore[0]));
        return p;
    }();
    return plane;
}
bool coastOn = true;   // false: a map without the baked coast
#define SS_FOAM_TEX foamLace
#define SS_SHORE_PLANE shorePlane()
#define SS_SHORE_SIDE kSide
#define SS_SHORE_HALF kHalf
#define SS_SHORE_ON coastOn
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4244 4305 4505 4456 5030)   // double literals into float: the shader has no suffixes; [[unroll]]
#endif
#include "../../shaders/vulkan/include/shore_surf.slang"
// And what the atoll sea (water_atoll.slang, item 1080) uses on top.
#include "../../shaders/vulkan/include/water_atoll.slang"
#include "../../shaders/vulkan/include/water_shallow.slang"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

constexpr int kSteps = 4000;   // over one wave period: 1.8 ms each

// Runs f(wave) over the last period of wave n and the first of wave n + 1; returns the largest change between two steps and, apart, the
// change across the wrap.
struct Jump { float step = 0, wrap = 0, highest = 0; };
template <class F> Jump jumps(float n, float2 dir, float expo, const F& f) {
    Jump j;
    float last = 0;
    for (int i = 0; i <= 2 * kSteps; ++i) {
        SurfWave w;
        const bool next = i > kSteps;
        w.n = n + (next ? 1.0f : 0.0f);
        w.u = static_cast<float>(next ? i - kSteps : i) / static_cast<float>(kSteps);
        w.dir = dir; w.expo = expo; w.climb = 0;
        const float v = f(w);
        if (i > 0) j.step = std::max(j.step, std::fabs(v - last));
        if (i == kSteps) {   // the same moment, seen as the start of the next wave
            SurfWave start = w;
            start.n = n + 1.0f; start.u = 0.0f;
            j.wrap = std::fabs(f(start) - v);
        }
        j.highest = std::max(j.highest, v);
        last = v;
    }
    return j;
}
constexpr float kWrap = 2.0e-4f, kStep = 0.03f;   // a step the eye takes for a jump was 0.17 to 0.23 (review 12-22)
} // namespace shoresurf

TEST_CASE("ShoreSurf/rock foam goes over from wave to wave without a jump") {
    using namespace shoresurf;
    const float2 dir(0.36f, 0.93f);
    Jump worst;
    for (int wave = 0; wave < 6; ++wave)
        for (const float radius : {2.0f, 9.0f, 25.0f})
            for (const float off : {0.0f, 1.5f, 4.0f, 9.0f})
                for (int a = 0; a < 8; ++a) {
                    const float t = 0.785398f * static_cast<float>(a);
                    const float2 delta = float2(std::cos(t), std::sin(t)) * (radius + off);
                    const float2 wp = float2(1310.0f, -870.0f) + delta;
                    const Jump j = jumps(static_cast<float>(wave), dir, 1.0f, [&](const SurfWave& w) { return ssRock(wp, delta, radius, 31.0f, w, 0.5f); });
                    worst.step = std::max(worst.step, j.step); worst.wrap = std::max(worst.wrap, j.wrap); worst.highest = std::max(worst.highest, j.highest);
                }
    CAPTURE(worst.wrap); CAPTURE(worst.step);
    CHECK(worst.wrap < kWrap);
    CHECK(worst.step < kStep);
    CHECK(worst.highest > 0.4f);   // still a burst on the side the wave hits
}

TEST_CASE("ShoreSurf/breaker foam and slope go over from wave to wave without a jump") {
    using namespace shoresurf;
    // Strengths of four waves in a row, with a strong one before a wave that does not break at all.
    const std::array<std::array<float, 4>, 4> rows = {{{0.7f, 0.0f, 0.7f, 0.0f}, {0.1f, 0.7f, 0.3f, 0.6f}, {0.7f, 0.7f, 0.7f, 0.7f}, {0.0f, 0.0f, 0.7f, 0.2f}}};
    for (const auto& b : rows) {
        for (const float front : {0.025f, 0.2f}) {
            const auto crest = [&](const SurfWave& w) {
                const auto i = static_cast<size_t>(w.n);   // 1 or 2
                return i == 1 ? ssCrest(b[0], b[1], b[2], w.u, front) : ssCrest(b[1], b[2], b[3], w.u, front);
            };
            for (const Jump& j : {jumps(1.0f, float2(0.0f, 1.0f), 1.0f, [&](const SurfWave& w) { return std::max(crest(w).now, crest(w).before); }),
                                  jumps(1.0f, float2(0.0f, 1.0f), 1.0f, [&](const SurfWave& w) { return crest(w).fresh; }),
                                  jumps(1.0f, float2(0.0f, 1.0f), 1.0f, [&](const SurfWave& w) { return crest(w).slope; })}) {
                CAPTURE(j.wrap); CAPTURE(j.step);
                CHECK(j.wrap < kWrap);
                CHECK(j.step < kStep);
            }
        }
    }
}

TEST_CASE("ShoreSurf/film and wet sand go over from wave to wave without a jump") {
    using namespace shoresurf;
    Jump film, wet;
    const auto take = [](Jump& worst, const Jump& j) { worst.step = std::max(worst.step, j.step); worst.wrap = std::max(worst.wrap, j.wrap); worst.highest = std::max(worst.highest, j.highest); };
    for (int wave = 2; wave < 7; ++wave)
        for (int place = 0; place < 2; ++place)
            for (const float z : {0.0f, 0.05f, 0.3f, 1.0f, 3.0f, 4.5f})   // the sweeps below take the whole range; this one names the wrap itself
                for (const float soft : {0.02f, 0.4f}) {
                    const float2 at(137.0f * static_cast<float>(place), -61.0f * static_cast<float>(place));
                    const auto n = static_cast<float>(wave);
                    const float2 dir(0.0f, 1.0f);
                    take(film, jumps(n, dir, 1.0f, [&](const SurfWave& w) { return ssSand(at, w, z, 0.0f, soft).film; }));
                    take(wet, jumps(n, dir, 1.0f, [&](const SurfWave& w) { return ssSand(at, w, z, 0.0f, soft).wet; }));
                }
    CAPTURE(film.wrap); CAPTURE(wet.wrap); CAPTURE(film.step); CAPTURE(wet.step);
    CHECK(film.wrap < kWrap); CHECK(wet.wrap < kWrap);
    // The lip runs up the sand 1 to 3 wu in a second, so a fixed point sees it come in a few hundredths of a period: no jump, but fast.
    CHECK(film.step < 0.1f); CHECK(wet.step < 0.1f);
    CHECK(film.highest > 0.9f); CHECK(wet.highest > 0.9f);
}

// ---- the whole range the shaders can pass, not chosen examples ----
// A jump keeps its size however short the step; a fast but smooth change does not. So every interval in which the result changes by more than
// 0.01 is halved, toward the larger change, down to 0.1 ms, 0.0005 of height or 0.0005 wu. What is left there must be below kSweep.
namespace shoresurf {
constexpr float kSweep = 0.02f;
template <size_t N> float change(const std::array<float, N>& a, const std::array<float, N>& b) {
    float c = 0;
    for (size_t i = 0; i < N; ++i) c = std::max(c, std::fabs(a[i] - b[i]));
    return c;
}
struct Sweep { float jump = 0, at = 0, high = 0; };
template <class F> void sweep(Sweep& worst, double from, double to, double step, double fine, const F& f) {
    auto last = f(static_cast<float>(from));
    for (double x = from + step; x < to; x += step) {
        auto now = f(static_cast<float>(x));
        for (const float v : now) worst.high = std::max(worst.high, v);
        if (change(now, last) > 0.01f) {
            double lo = x - step, hi = x;
            auto a = last, b = now;
            while (hi - lo > fine) {
                const double m = 0.5 * (lo + hi);
                const auto c = f(static_cast<float>(m));
                if (change(a, c) > change(c, b)) { hi = m; b = c; } else { lo = m; a = c; }
            }
            if (change(a, b) > worst.jump) { worst.jump = change(a, b); worst.at = static_cast<float>(hi); }
        }
        last = now;
    }
}
constexpr double kPeriod = 6.2831853 / (0.91 * 0.95);   // seconds between two waves
constexpr double kTime = 1.0e-4, kWide = 5.0e-4;
constexpr float kPixels[] = {0.1f, 0.5f, 3.0f, 12.0f, 40.0f, 76.0f, 152.0f, 500.0f};   // world units one pixel spans
constexpr float kSlopes[] = {0.01f, 0.05f, 0.1f, 0.2f, 0.31f, 0.45f, 0.59f, 0.8f, 2.0f};
// A new place and start time for every case, so that the cases do not all look at the same waves.
struct Case { float2 at; float time; };
Case place(int i) {
    const auto k = static_cast<float>(i);
    return {float2(-3900.0f + std::fmod(k * 611.7f, 7800.0f), -3900.0f + std::fmod(k * 397.3f, 7800.0f)), 20.0f + std::fmod(k * 13.77f, 400.0f)};
}
using Ground = std::array<float, 5>;
Ground ground(float2 at, float z, float tanS, float px, float time, float open = 1.0f) {
    const SurfGround g = ssGround(at, z, float2(0.0f, -1.0f), tanS, px, time, open);
    return {g.wet, g.gloss, g.film, g.pale, ssGroundFoam(at, z, float2(0.0f, -1.0f), tanS, px, float2(px, 0), float2(0, px), time, open)};
}
// What water_geom.frag does with the breakers: the foam it draws and the slope at one place.
std::array<float, 2> breakers(float2 at, float h, float d, float strength, float px, float time) {
    if (!(h < 16.0f && d < SS_REACH_WU)) return {0, 0};
    const SurfWave w = ssWave(at, float2(0.0f, 1.0f), 1.0f, time);
    const float s = strength * ssSurfZone(h, d);
    const SurfCrest c = ssCrest(ssBreak(at, w.n - 1.0f, h, d, s), ssBreak(at, w.n, h, d, s), ssBreak(at, w.n + 1.0f, h, d, s), w.u, max(0.025f, 1.5f * px * SS_K0 / SS_TWO_PI));
    return {ssFoam(at, w, ssSeaFront(c, at, w, h, d, s), float2(px, 0), float2(0, px), px), c.slope};
}
std::array<float, 1> rockFoam(float2 rock, float angle, float off, float radius, float px, float time) {
    if (off > ssRockReach(radius)) return {0};
    const float2 delta = float2(std::cos(angle), std::sin(angle)) * (radius + off);
    return {ssRock(rock + delta, delta, radius, 31.0f, ssWave(rock, float2(0.0f, 1.0f), 1.0f, time), px)};
}
} // namespace shoresurf

TEST_CASE("ShoreSurf/sweep: the ground has no jump in height, in time or along the coast, for every slope and pixel size") {
    using namespace shoresurf;
    Sweep height, time, coast;
    int i = 0;
    for (const float tanS : kSlopes)
        for (const float px : kPixels) {
            for (int k = 0; k < 12; ++k) {
                const Case c = place(++i);
                sweep(height, -45.0, 20.0, 0.02, kWide, [&](float z) { return ground(c.at, z, tanS, px, c.time); });
            }
            for (const float z : {-1.0f, -0.4f, -0.01f, 0.01f, 0.3f, 1.0f, 2.0f, 3.5f, 5.0f, 6.0f, 6.9f, 7.1f, 7.8f, 8.7f, 10.0f, 13.0f}) {
                const Case c = place(++i);
                sweep(time, c.time, c.time + 4.0 * kPeriod, 0.02, kTime, [&](float t) { return ground(c.at, z, tanS, px, t); });
                sweep(coast, 0.0, 300.0, 0.15, kWide, [&](float x) { return ground(c.at + float2(x, 0.3f * x), z, tanS, px, c.time); });
            }
        }
    CAPTURE(height.jump); CAPTURE(height.at); CAPTURE(time.jump); CAPTURE(time.at); CAPTURE(coast.jump); CAPTURE(coast.at);
    CHECK(height.jump < kSweep); CHECK(time.jump < kSweep); CHECK(coast.jump < kSweep);
    CHECK(height.high > 0.9f); CHECK(time.high > 0.9f);
}

TEST_CASE("ShoreSurf/still water (1091): no foam, film or washed rock, a thin damp line only, and no jump from still to open sea") {
    using namespace shoresurf;
    Sweep height, open;
    int i = 0;
    for (const float tanS : kSlopes)
        for (const float px : kPixels)
            for (int k = 0; k < 6; ++k) {
                const Case c = place(++i);
                for (float z = -45.0f; z < 20.0f; z += 0.05f) {
                    CAPTURE(tanS); CAPTURE(px); CAPTURE(z);
                    const Ground still = ground(c.at, z, tanS, px, c.time, 0.0f);
                    CHECK(still[1] == 0.0f); CHECK(still[2] == 0.0f); CHECK(still[3] == 0.0f); CHECK(still[4] == 0.0f);
                    if (z >= 1.5f) CHECK(still[0] == 0.0f);
                    if (z <= -SS_SEAM) CHECK(still[0] == ground(c.at, z, tanS, px, c.time)[0]);   // the bed under the water is as before
                }
                sweep(height, -45.0, 20.0, 0.02, kWide, [&](float z) { return ground(c.at, z, tanS, px, c.time, 0.0f); });
                sweep(height, -45.0, 20.0, 0.02, kWide, [&](float z) { return ground(c.at, z, tanS, px, c.time, 0.4f); });
                for (const float z : {0.05f, 0.4f, 1.0f, 2.5f, 5.0f})
                    sweep(open, 0.0, 1.0, 0.002, 1.0e-6, [&](float o) { return ground(c.at, z, tanS, px, c.time, o); });
            }
    CAPTURE(height.jump); CAPTURE(height.at); CAPTURE(open.jump); CAPTURE(open.at);
    CHECK(height.jump < kSweep); CHECK(open.jump < kSweep);
}

TEST_CASE("ShoreSurf/sweep: the sand of any strength and pixel height has no jump") {
    using namespace shoresurf;
    Sweep height, time;
    int i = 0;
    const auto sand = [](const Case& c, float expo, float z, float jitter, float soft, float t) {
        SurfWave w = ssWave(c.at, float2(0.0f, 1.0f), 1.0f, t);
        w.expo = expo;
        const SurfSand s = ssSand(c.at, w, z, jitter, soft);
        return std::array<float, 2>{s.film, s.wet};
    };
    for (const float expo : {0.0f, 0.3f, 1.0f})
        for (const float soft : {0.001f, 0.05f, 0.5f, 5.0f, 60.0f, 300.0f})
            for (const float jitter : {-0.675f, 0.0f, 0.675f}) {
                for (int k = 0; k < 6; ++k) {
                    const Case c = place(++i);
                    sweep(height, -2.0, 20.0, 0.02, kWide, [&](float z) { return sand(c, expo, z, jitter, soft, c.time); });
                }
                for (const float z : {-0.5f, 0.0f, 0.1f, 1.0f, 3.0f, 5.0f, 7.0f}) {
                    const Case c = place(++i);
                    sweep(time, c.time, c.time + 4.0 * kPeriod, 0.01, kTime, [&](float t) { return sand(c, expo, z, jitter, soft, t); });
                }
            }
    CAPTURE(height.jump); CAPTURE(height.at); CAPTURE(time.jump); CAPTURE(time.at);
    CHECK(height.jump < kSweep); CHECK(time.jump < kSweep);
}

TEST_CASE("ShoreSurf/sweep: the breakers have no jump in time, depth, distance or along the coast, for every strength and pixel size") {
    using namespace shoresurf;
    Sweep time, depth, distance, coast;
    int i = 0;
    for (const float strength : {0.0f, 0.1f, 0.4f, 0.75f, 1.0f})
        for (const float px : kPixels)
            for (int k = 0; k < 8; ++k) {
                const Case c = place(++i);
                const float h = 0.2f + 1.9f * static_cast<float>(k), d = 108.0f - 14.0f * static_cast<float>(k);
                sweep(time, c.time, c.time + 4.0 * kPeriod, 0.01, kTime, [&](float t) { return breakers(c.at, h, d, strength, px, t); });
                sweep(depth, 0.0, 18.0, 0.01, kWide, [&](float x) { return breakers(c.at, x, d, strength, px, c.time); });
                sweep(distance, 0.0, 112.0, 0.05, kWide, [&](float x) { return breakers(c.at, h, x, strength, px, c.time); });
                sweep(coast, 0.0, 300.0, 0.05, kWide, [&](float x) { return breakers(c.at + float2(x, 0.3f * x), h, d, strength, px, c.time); });
            }
    CAPTURE(time.jump); CAPTURE(time.at); CAPTURE(depth.jump); CAPTURE(depth.at); CAPTURE(distance.jump); CAPTURE(distance.at); CAPTURE(coast.jump);
    CHECK(time.jump < kSweep); CHECK(depth.jump < kSweep); CHECK(distance.jump < kSweep); CHECK(coast.jump < kSweep);
    CHECK(time.high > 0.4f);
}

TEST_CASE("ShoreSurf/sweep: the foam of a rock has no jump in time or away from the stone, for every radius and pixel size") {
    using namespace shoresurf;
    Sweep time, away, round;
    int i = 0;
    for (const float radius : {0.5f, 2.0f, 9.0f, 25.0f, 60.0f})
        for (const float px : kPixels)
            for (int k = 0; k < 8; ++k) {
                const Case c = place(++i);
                const float angle = 0.785398f * static_cast<float>(k) + 0.2f, off = ssRockReach(radius) * 0.14f * static_cast<float>(k);
                sweep(time, c.time, c.time + 4.0 * kPeriod, 0.01, kTime, [&](float t) { return rockFoam(c.at, angle, off, radius, px, t); });
                sweep(away, -0.5 * radius, ssRockReach(radius) + 5.0, 0.02, kWide, [&](float x) { return rockFoam(c.at, angle, x, radius, px, c.time); });
                sweep(round, 0.0, 6.3, 0.002, 1.0e-5, [&](float a) { return rockFoam(c.at, a, off, radius, px, c.time); });
            }
    CAPTURE(time.jump); CAPTURE(time.at); CAPTURE(away.jump); CAPTURE(away.at); CAPTURE(round.jump); CAPTURE(round.at);
    CHECK(time.jump < kSweep); CHECK(away.jump < kSweep); CHECK(round.jump < kSweep);
    CHECK(time.high > 0.4f);
}

// 1086: one foam on both sides of the waterline, one draw for how hard a wave breaks and how far it climbs, one crest for a whole beach.
TEST_CASE("ShoreFoam/seam: while a wave runs up, the sea and the sand show the same foam at the waterline") {
    using namespace shoresurf;
    double worst = 0, sea = 0, sand = 0, apart = 0, more = 0;
    int seen = 0;
    for (int i = 0; seen < 1000 && i < 40000; ++i) {
        const Case c = place(i);
        const float x = c.at.x * 0.8f, tanS = 0.05f;
        const auto waterline = [](float px) {   // the still waterline there: coastHeight is 0
            float lo = -1500, hi = 1500;
            for (int k = 0; k < 40; ++k) { const float y = 0.5f * (lo + hi); (coastHeight(px, y) < 0 ? lo : hi) = y; }
            return float2(px, hi);
        };
        const float2 at = waterline(x);
        const SurfWave w = ssWave(at, float2(0.0f, 1.0f), 1.0f, c.time);
        if (w.u < 0.04f || w.u > 0.26f || w.expo < 0.3f) continue;
        ++seen;
        float a = 0, b = 0;   // mean over 24 wu of coast, as the eye takes a stretch of it
        for (int k = 0; k < 24; ++k) {
            const float2 p = waterline(x + static_cast<float>(k));
            a += breakers(p + float2(0, -1), tanS, 1.0f, 0.75f, 0.5f, c.time)[0];
            b += ssGroundFoam(p + float2(0, 1), tanS, float2(0.0f, -1.0f), tanS, 0.5f, float2(0.5f, 0), float2(0, 0.5f), c.time, 1.0f);
        }
        sea += a / 24; sand += b / 24;
        worst = std::max(worst, static_cast<double>(std::fabs(a - b) / 24));
        apart += std::fabs(a - b) / 24; more += std::max(a, b) / 24;
    }
    CAPTURE(seen); CAPTURE(worst); CAPTURE(sea / seen); CAPTURE(sand / seen);
    MESSAGE("foam 1 wu to sea " << sea / seen << ", 1 wu to land " << sand / seen << ", mean difference place by place " << 100 * apart / more << " %, largest " << worst);
    CHECK(seen == 1000);
    CHECK(sea / seen > 0.03);
    CHECK(std::fabs(sea - sand) <= 0.25 * std::max(sea, sand));
    CHECK(apart <= 0.25 * more);   // place by place too: the two lines 2 wu apart cut the same lace at slightly different spots, no more than that
}

TEST_CASE("ShoreFoam/seam: at every depth the sea's foam over the sand's foam hides what the foam alone would") {
    using namespace shoresurf;
    double worst = 0;
    for (int f = 0; f <= 75; ++f)
        for (int d = 0; d <= 100; ++d) {
            const float foam = 0.01f * static_cast<float>(f), depth = 0.01f * static_cast<float>(d);
            const float sand = foam * ssUnderSea(depth), sea = ssSeaShare(foam, depth);
            worst = std::max(worst, std::fabs(1.0 - (1.0 - sand) * (1.0 - sea) - foam));
        }
    CHECK(worst < 1.0e-4);
    CHECK(ssSeaShare(0.5f, 0.0f) < 1.0e-4f);
    CHECK(ssSeaShare(0.5f, 0.5f) > 0.4999f);
}
TEST_CASE("ShoreFoam/one draw:the wave that breaks hard is the wave that climbs far") {
    using namespace shoresurf;
    double sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
    const int n = 4000;
    for (int i = 0; i < n; ++i) {
        const Case c = place(i);
        const auto wave = static_cast<float>(i % 97);
        const double x = ssBreak(c.at, wave, 0.0f, 0.0f, 1.0f), y = ssRunTop(c.at, wave, 1.0f);
        sx += x; sy += y; xx += x * x; yy += y * y; xy += x * y;
    }
    const double r = (n * xy - sx * sy) / std::sqrt((n * xx - sx * sx) * (n * yy - sy * sy));
    MESSAGE("strength and run-up go together: r = " << r);
    CHECK(r >= 0.8);
}

TEST_CASE("ShoreFoam/coast: a crest turns to the beach, takes no notch of it along, and a hollow the sea cannot reach stays dry") {
    using namespace shoresurf;
    const auto& plane = shorePlane();
    const auto at = [&](float x, float y) { return ssShore(float2(x, y)); };
    // The way to the land points at the land (north here) along the whole beach.
    for (float x = -3000; x < 3000; x += 100) {
        const float4 s = at(x, 350.0f * std::sin(x / 1100.0f) - 100.0f);
        CAPTURE(x);
        CHECK(s.z / std::sqrt(s.y * s.y + s.z * s.z) > 0.8f);
    }
    // The 60 wu ripples of the shoreline (565 wu long) reach a crest 100 wu out with less than a third of their height, the 140 wu wide head hardly.
    const auto crestY = [&](float x) {   // where the arrival (without the drift along the coast) equals that of a point off the plain shore
        return at(x, 350.0f * std::sin(x / 1100.0f) - 200.0f).x - 1.1f * mc2::surfshore::drift(x / 1400.0f + 31.7f, (350.0f * std::sin(x / 1100.0f) - 200.0f) / 1400.0f + 12.3f);
    };
    CHECK(std::fabs(crestY(900.0f) - 0.5f * (crestY(620.0f) + crestY(1180.0f))) * 114.0f < 60.0f);
    // A hollow behind a ridge: the sea must rise to the top of the ridge first. The same sand without the ridge is reached at its own height.
    const auto climbAt = [&](float ridge, int row) {
        constexpr int n = 40, sand = 20;   // rows 0 .. 20 are land, one row 32 wu
        std::vector<float> h(static_cast<size_t>(n) * n);
        for (int j = 0; j < n; ++j) {
            const int k = sand - j;   // rows inland
            const float up = k < 0 ? static_cast<float>(k) : k == 0 ? 1.0f : k == 2 ? 2.0f + ridge : k <= 4 ? 2.0f : 2.0f + 3.0f * static_cast<float>(k - 4);
            for (int i = 0; i < n; ++i) h[static_cast<size_t>(j) * n + i] = up;
        }
        return mc2::surfshore::build(h, n, 0.0f, 640.0f)[static_cast<size_t>(sand - row) * n + n / 2].climb;
    };
    CHECK(climbAt(3.0f, 3) - climbAt(0.0f, 3) == doctest::Approx(3.0f).epsilon(0.001));
    CHECK(climbAt(0.0f, 1) == 0.0f);
    float onBeach = 0;
    for (int j = 0; j < kSide; ++j)
        for (int i = 0; i < kSide; ++i) {
            const float x = static_cast<float>(i) * 32.0f - kHalf, y = kHalf - static_cast<float>(j) * 32.0f, h = coastHeight(x, y);
            const float climb = plane[plane.size() - static_cast<size_t>(4) * kSide * kSide + 4 * (static_cast<size_t>(j) * kSide + i) + 3];
            if (h >= 0 && h < 2.0f && std::fabs(x) < 3500) onBeach = std::max(onBeach, climb * (std::fabs(x + 600) > 200 ? 1.0f : 0.0f));
        }
    CAPTURE(onBeach);
    CHECK(onBeach < 0.5f);
}

// 1082: waterRocks() of water_geom.frag.slang itself, on the lists that placeRocks() makes, against waterRocksAll(): the same code without its
// distance test, looking at every rock. Equal means that nothing of a rock is drawn past ssRockReach and that no tile leaves a rock out.
namespace shoresurf {
struct RockSeed { float x = 0; std::array<float, 3> unused{}; };
struct ReactiveRock { float4 circle; RockSeed seed; };
struct RockLists {
    std::array<ReactiveRock, mc2::waterreactive::kRockCapacity> rocks;
    std::array<uint, mc2::waterreactive::kRockGrid> rockRanges;
    std::array<uint, mc2::waterreactive::kRockCapacity * mc2::waterreactive::kRockTiles> rockIndices;
};
static_assert(sizeof(RockLists) == sizeof(mc2::waterreactive::GpuFrame) - offsetof(mc2::waterreactive::GpuFrame, rocks));
RockLists reactiveBuffer;
inline uint min(uint a, uint b) { return b < a ? b : a; }
inline uint firstbitlow(uint v) { return static_cast<uint>(std::countr_zero(v)); }
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4244 4305 4505 4456)
#endif
#include "water_rocks.inc"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
} // namespace shoresurf

TEST_CASE("WaterRocks/tiles: with the tile lists the shader draws every rock as it does when each pixel looks at all of them") {
    using namespace shoresurf;
    namespace wr = mc2::waterreactive;
    struct Place { float2 at; float footprint, coast, time; };
    auto frame = std::make_unique<wr::GpuFrame>();
    uint32_t h = 11;
    const auto next = [&h] { h = h * 1664525u + 1013904223u; return static_cast<float>(h >> 16) / 65536.0f; };
    int drawn = 0, nearTheEnd = 0;
    uint32_t longest = 0;
    float worst = 0;
    for (const float2 centre : {float2(0, 0), float2(-2816, 40), float2(9000, -7000), float2(-6300, 11900)}) {
        std::vector<wr::Rock> rocks;
        for (int i = 0; i < 90; ++i)   // every radius from the smallest rock to the largest, every strength, some of them in heaps
            rocks.push_back(wr::rockAt(centre.x + (i % 2 ? 700.0f : 90.0f) * (next() - 0.5f), centre.y + (i % 2 ? 700.0f : 90.0f) * (next() - 0.5f),
                                       1.5f + 58.5f * static_cast<float>(i) / 89.0f, i % 4 < 2 ? 1.0f : next()));
        std::vector<Place> places;
        for (const wr::Rock& r : rocks)
            for (int k = 0; k < 8; ++k)
                for (const float share : {-0.1f, 0.05f, 0.3f, 0.6f, 0.76f, 0.85f, 0.93f, 0.98f, 1.0f, 1.02f, 1.3f}) {
                    const float a = 0.785398f * static_cast<float>(k) + next(), d = r.radius + share * wr::ssRockReach(r.radius);
                    places.push_back({float2(r.x + d * std::cos(a), r.y + d * std::sin(a)), k % 2 ? 0.2f : 60.0f * next(), next(), 400.0f * next()});
                }
        const auto draw = [&places](auto&& rocksAt) {
            std::vector<std::array<float, 4>> out;
            for (const Place& p : places) {
                const float4 v = rocksAt(p.at, p.footprint, float2(0.6f, 0.8f), p.coast, p.time);
                out.push_back({v.xy.x, v.xy.y, v.z, v.w});
            }
            return out;
        };
        *frame = {};
        wr::Buffer b;
        b.snapshot(1.25f, *frame, rocks, centre.x + 100.0f, centre.y);
        std::memcpy(&reactiveBuffer, frame->rocks.data(), sizeof(reactiveBuffer));
        for (const uint range : reactiveBuffer.rockRanges) longest = std::max(longest, range >> 16);
        const auto tiles = draw(waterRocks);
        reactiveBuffer.rockRanges.fill(static_cast<uint>(rocks.size()) << 16);
        std::iota(reactiveBuffer.rockIndices.begin(), reactiveBuffer.rockIndices.end(), 0u);
        const auto all = draw(waterRocksAll);
        for (size_t i = 0; i < all.size(); ++i) {
            for (size_t c = 0; c < 4; ++c) worst = std::max(worst, std::fabs(tiles[i][c] - all[i][c]));
            drawn += all[i][2] > 0.01f || all[i][3] > 0.01f;
        }
        // A rock alone still shows something close to its end, so the end is where the shader's is, not somewhere in empty water.
        reactiveBuffer.rockRanges.fill(1u << 16);
        for (const float share : {0.85f, 0.93f, 0.98f}) {
            const float4 circle = reactiveBuffer.rocks[0].circle;
            const float4 v = waterRocks(circle.xy + float2(circle.z + share * ssRockReach(circle.z), 0), 60.0f, float2(0.6f, 0.8f), 1.0f, 3.0f);
            nearTheEnd += v.z > 0.0f;
        }
    }
    CAPTURE(worst); CAPTURE(drawn); CAPTURE(nearTheEnd); CAPTURE(longest);
    CHECK(worst <= 1.0e-6f);
    CHECK(drawn > 5000); CHECK(nearTheEnd == 12);
    CHECK(longest > 32);   // the shader takes a list in blocks of 32
    // The point of the short lists: a small rock is in the tiles it touches, four at most.
    *frame = {};
    wr::Buffer b;
    b.snapshot(1.25f, *frame, std::vector<wr::Rock>{wr::rockAt(127, 129, 5)}, 0, 0);
    uint32_t entries = 0;
    for (const uint32_t range : frame->rockRanges) entries += range >> 16;
    CHECK(entries == 4);
}

TEST_CASE("WaterDepth/steep shore: no deeper place shows the bed again, whatever the coarse height grid holds") {
    using namespace shoresurf;
    const auto light = [](float wu) { return std::exp(-2.0f * AT_K.z * wu); };   // share of the bed's light that comes up: the clearest water, from straight above
    float back = 0, deep = 0, softer = 0, shelf = 0, low = 1.0e9f;
    for (int k = 0; k <= 320; ++k) {   // the coarse grid may lie up to 160 wu under the water
        const float soft = 0.5f * static_cast<float>(k);
        float least = 1.0f, lastShelf = 0;
        for (int i = 0; i <= 1600; ++i) {
            const float depth = 0.05f * static_cast<float>(i), c = ws_colour_depth(soft, depth), s = ws_shelf_depth(soft, depth);
            (soft <= 60.0f ? back : deep) = std::max(soft <= 60.0f ? back : deep, light(c) - least); shelf = std::max(shelf, lastShelf - s);
            softer = std::max(softer, light(ws_colour_depth(soft + 0.5f, depth)) - light(c));
            low = std::min(low, c - std::min(depth, 34.0f));
            if (soft >= 34.0f && s != soft) FAIL("a flat shelf no longer has its soft depth");
            least = std::min(least, light(c)); lastShelf = std::max(lastShelf, s);
        }
    }
    CAPTURE(back); CAPTURE(deep); CAPTURE(softer); CAPTURE(shelf); CAPTURE(low);
    CHECK(back < 0.001f);      // out from the shore the light from the bed only falls (a quarter of a step of 255 allowed)
    CHECK(deep < 0.005f);      // a grid deeper than 60 wu hands over to the true depth at 48 to 70 wu: at most one step of 255
    CHECK(softer < 0.001f);    // the soft depth rises on the way out: that may not bring it back either
    CHECK(shelf < 1.0e-4f);    // the atoll's shallows (atShallow) read this one
    CHECK(low > -1.0e-4f);     // beside a cliff the grid is dry (soft = 0): 34 wu of water still hide the bed
}

// ---- the atoll sea (water_atoll.slang, water_atoll_swell.slang) ----
TEST_CASE("AtollSwell/sweep: the swell has no jump in time, along any way or when the camera zooms, and stays as low as a real one") {
    using namespace shoresurf;
    Sweep time, away, zoom;
    float highest = 0, highestShoal = 0;
    int i = 0;
    const auto swell = [](float2 at, float t, float strength, float rise, float px) {
        const AtollSwell s = atSwell(at, t, strength, rise, px);
        return std::array<float, 3>{s.slope.x, s.slope.y, s.crest};
    };
    for (const float strength : {0.2f, 0.6f, 1.0f})   // the shader passes 1 at most
        for (const float rise : {0.0f, 0.4f, 1.0f})
            for (const float px : kPixels) {
                const Case c = place(++i);
                sweep(time, c.time, c.time + 45.0, 0.01, kTime, [&](float t) { return swell(c.at, t, strength, rise, px); });
                sweep(away, 0.0, 1500.0, 0.25, kWide, [&](float x) { return swell(c.at + float2(0.3f * x, x), c.time, strength, rise, px); });
            }
    for (int k = 0; k < 40; ++k) {
        const Case c = place(++i);
        sweep(zoom, 0.0, 40.0, 0.05, kWide, [&](float px) { return swell(c.at, c.time, 1.0f, 1.0f, px); });
        const AtollSwell far = atSwell(c.at, c.time, 1.0f, 1.0f, 22.0f);
        CHECK((far.slope.x == 0.0f && far.slope.y == 0.0f && far.crest == 0.0f));   // a swell too fine for the pixels is gone, it does not flicker
        for (const float rise : {0.0f, 1.0f}) {   // the height in wu of ten minutes of waves passing one place: crest = 0.4 z, height = AT_LIFT z
            float low = 0, high = 0;
            for (float t = 0; t < 600.0f; t += 0.1f) {
                const float z = atSwell(c.at, t, 1.0f, rise, 0.0f).crest * AT_LIFT / 0.4f;
                low = std::min(low, z); high = std::max(high, z);
            }
            (rise > 0 ? highestShoal : highest) = std::max(rise > 0 ? highestShoal : highest, high - low);
        }
    }
    CAPTURE(time.jump); CAPTURE(time.at); CAPTURE(away.jump); CAPTURE(away.at); CAPTURE(zoom.jump); CAPTURE(highest); CAPTURE(highestShoal);
    CHECK(time.jump < kSweep); CHECK(away.jump < kSweep); CHECK(zoom.jump < kSweep);
    CHECK(time.high > 0.9f);
    // Trough to crest, never more than twice the sum of the shares: 1.6 m on the open sea, 2.3 m in the shallows (a mech is 12 m tall).
    CHECK(highest > 3.0f); CHECK(highest < 8.1f); CHECK(highestShoal < 11.3f);
}

TEST_CASE("AtollSwell/slope: the slope the light sees is the slope of the waves that are there") {
    using namespace shoresurf;
    double both = 0, slope = 0, rise = 0;
    for (int k = 0; k < 4000; ++k) {
        const Case c = place(k);
        for (const float2 way : {float2(1, 0), float2(0, 1)}) {
            const float up = (atSwell(c.at + way * 0.5f, c.time, 1.0f, 0.0f, 0.0f).crest - atSwell(c.at - way * 0.5f, c.time, 1.0f, 0.0f, 0.0f).crest) * AT_LIFT / 0.4f;
            const float s = dot(atSwell(c.at, c.time, 1.0f, 0.0f, 0.0f).slope, way);
            both += up * s; slope += s * s; rise += up * up;
        }
    }
    CAPTURE(both / std::sqrt(slope * rise)); CAPTURE(slope / rise);
    CHECK(both / std::sqrt(slope * rise) > 0.98);
    CHECK(slope / rise == doctest::Approx(1.0).epsilon(0.03));
}

TEST_CASE("AtollPlace/sweep: the lagoon, the shallows and the mirrored sky have no edge that ends at a line") {
    using namespace shoresurf;
    Sweep across, along, shallow, bank, sky;
    int i = 0;
    for (const float slope : {0.0f, 1.0e-5f, 1.0e-4f, 3.0e-4f, 1.0e-3f})   // how fast the land closes in, per wu
        for (int k = 0; k < 12; ++k) {
            const Case c = place(++i);
            const auto at = [&](float2 p, float enclosed) { return std::array<float, 1>{atPlace(p, float3(0.6f * slope, 0.8f * slope, enclosed), 0.7f).lagoon}; };
            sweep(across, 0.0, 1.0, 1.0e-4, 1.0e-7, [&](float e) { return at(c.at, e); });
            sweep(along, 0.0, 1500.0, 0.25, kWide, [&](float x) { return at(c.at + float2(x, -0.4f * x), 0.57f + 0.02f * static_cast<float>(k - 6)); });
        }
    for (const float enclosed : {0.0f, 0.5f, 0.7f, 0.9f, 1.0f})
        for (const float lagoon : {0.0f, 0.6f, 1.0f})
            for (int k = 0; k < 4; ++k) {
                const Case c = place(++i);
                AtollPlace a; a.lagoon = lagoon; a.open = 0.7f;
                const auto at = [&](float2 p, float depth) {
                    const float2 s = atShallow(p, a, enclosed, depth);
                    if (!(s.x >= 0.0f && s.x <= 1.0f && s.y >= 0.0f && s.y <= 1.0f)) FAIL("a share outside 0 .. 1");
                    return std::array<float, 2>{s.x, s.y};
                };
                sweep(shallow, 0.0, 400.0, 0.1, kWide, [&](float depth) { return at(c.at, depth); });   // the beach term ends at 300
                sweep(bank, 0.0, 900.0, 0.1, kWide, [&](float x) { return at(c.at + float2(x, 0.7f * x), 40.0f * static_cast<float>(k)); });
                sweep(sky, 0.0, 3000.0, 0.25, kWide, [&](float x) { return std::array<float, 1>{atSky(c.at + float2(x, 0.7f * x), c.time, float2(0.0f))}; });
                sweep(sky, c.time, c.time + 60.0, 0.05, kTime, [&](float t) { return std::array<float, 1>{atSky(c.at, t, float2(0.0f))}; });
            }
    CAPTURE(across.jump); CAPTURE(across.at); CAPTURE(along.jump); CAPTURE(along.at); CAPTURE(shallow.jump); CAPTURE(shallow.at); CAPTURE(bank.jump); CAPTURE(sky.jump);
    CHECK(across.jump < kSweep); CHECK(along.jump < kSweep); CHECK(shallow.jump < kSweep); CHECK(bank.jump < kSweep); CHECK(sky.jump < kSweep);
    CHECK(across.high > 0.9f); CHECK(shallow.high > 0.8f); CHECK(sky.high > 0.95f);
}

TEST_CASE("ShoreSurf/the open-sea field is read at the vertex the terrain draws there (1091)") {
    // Vertex (i, j) sits at (i * 128 - halfMap, halfMap - j * 128) with halfMap = side * 64: the shader must read field[i + j * side] there.
    for (const int side : {60, 100, 120}) {
        const float halfMap = static_cast<float>(side) * 128.0f * 0.5f;
        for (const int i : {0, side / 2, side - 1})
            for (const int j : {0, side / 3, side - 1}) {
                CAPTURE(side);
                CAPTURE(i);
                CAPTURE(j);
                const shoresurf::float2 g = shoresurf::ssOpenSeaGrid(shoresurf::float2(i * 128.0f - halfMap, halfMap - j * 128.0f), side, halfMap);
                CHECK(g.x == static_cast<float>(i));
                CHECK(g.y == static_cast<float>(j));
            }
    }
}

TEST_CASE("StoneBase/a shore stone leaves out its flat base and keeps its sides; a stone of only base draws nothing (1161)") {
    using mc2_stone_base::baseTriangles;
    using mc2_stone_base::isStockStone;
    using mc2_stone_base::Triangle;
    CHECK(isStockStone("rock_island1"));
    CHECK(isStockStone("Rock_Clump01"));
    CHECK_FALSE(isStockStone("rock_"));
    CHECK_FALSE(isStockStone("rocket"));
    CHECK_FALSE(isStockStone("mystrock"));
    CHECK_FALSE(isStockStone("2civliving"));

    using P = std::array<float, 3>;   // model space, y up
    const P up{0, 1, 0};
    const std::vector<Triangle> stone{
        // 0, 1: the base, a square 40 wu wide at the lowest height, much wider than the stone (the pale disc under water)
        {{P{-20, 0, -20}, P{20, 0, -20}, P{20, 0, 20}}, up},
        {{P{-20, 0, -20}, P{20, 0, 20}, P{-20, 0, 20}}, up},
        // 2 .. 5: the stone, four steep sides up to its top
        {{P{-5, 0, -5}, P{5, 0, -5}, P{0, 10, 0}}, P{0, 0.45f, -0.89f}},
        {{P{5, 0, -5}, P{5, 0, 5}, P{0, 10, 0}}, P{0.89f, 0.45f, 0}},
        {{P{5, 0, 5}, P{-5, 0, 5}, P{0, 10, 0}}, P{0, 0.45f, 0.89f}},
        {{P{-5, 0, 5}, P{-5, 0, -5}, P{0, 10, 0}}, P{-0.89f, 0.45f, 0}},
        // 6: a level ledge well above the ground stays
        {{P{0, 6, 0}, P{2, 6, 0}, P{0, 6, 2}}, up},
        // 7: the underside at the lowest height faces down: it is not the disc seen from above
        {{P{-5, 0, -5}, P{5, 0, 5}, P{5, 0, -5}}, P{0, -1, 0}},
        // 8: nearly level (normal up 0.96, a length-2 normal) and inside the 0.25 wu band: base too
        {{P{-20, 0.1f, -20}, P{20, 0.2f, -20}, P{0, 0.25f, 20}}, P{0, 1.92f, 0.56f}},
        // 9: just too steep (up 0.94) inside the band: the stone's foot, it stays
        {{P{-20, 0, -20}, P{20, 0.2f, -20}, P{0, 0.1f, 20}}, P{0.34f, 0.94f, 0}},
        // 10: level but a corner 0.3 wu up, over the band: it stays
        {{P{-20, 0, -20}, P{20, 0.3f, -20}, P{0, 0, 20}}, up},
        // 11: no authored normal: it stays
        {{P{-20, 0, -20}, P{20, 0, -20}, P{0, 0, 20}}, P{0, 0, 0}},
    };
    const std::vector<uint8_t> drop = baseTriangles(stone);
    REQUIRE(drop.size() == stone.size());
    CHECK(drop == std::vector<uint8_t>{1, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0});

    // The base is found from the lowest corner, wherever the model's origin sits, so every LOD cuts at its own foot.
    std::vector<Triangle> lifted = stone;
    for (Triangle& t : lifted)
        for (P& p : t.corners) p[1] += 37.5f;
    CHECK(baseTriangles(lifted) == drop);

    // A stone with no flat base keeps every triangle.
    const std::vector<uint8_t> sides = baseTriangles(std::span<const Triangle>(stone).subspan(2, 5));
    CHECK(std::count(sides.begin(), sides.end(), uint8_t{1}) == 0);
    // A stone that is nothing but its base loses all of it: there is nothing to draw.
    CHECK(baseTriangles(std::span<const Triangle>(stone).first(2)) == std::vector<uint8_t>{1, 1});
    CHECK(baseTriangles({}).empty());
}

TEST_CASE("StoneBase/the cut drops only the marked triangles in author order; a stone with none left skips its draw (1161)") {
    using mc2_stone_base::keepUndropped;
    using mc2_stone_base::nothingLeftToDraw;
    // The index list of one mesh (a triangle is its three vertex indices); the vertex list is not passed, so it cannot change.
    using Tri = std::array<uint32_t, 3>;
    const std::vector<Tri> authored{{0, 1, 2}, {0, 2, 3}, {4, 5, 6}, {4, 6, 7}, {8, 9, 10}};
    std::vector<Tri> list = authored;
    const std::vector<uint8_t> drop{1, 1, 0, 0, 1};
    CHECK(keepUndropped(list, drop) == 2);
    CHECK(list == std::vector<Tri>{{4, 5, 6}, {4, 6, 7}});

    // A drop list of the wrong length (a LOD whose triangles were not counted) leaves the mesh as it is.
    list = authored;
    CHECK(keepUndropped(list, std::vector<uint8_t>{1, 1}) == authored.size());
    CHECK(list == authored);
    // Nothing marked: nothing goes.
    CHECK(keepUndropped(list, std::vector<uint8_t>(authored.size(), 0)) == authored.size());
    CHECK(list == authored);
    // All marked: the mesh is empty.
    CHECK(keepUndropped(list, std::vector<uint8_t>(authored.size(), 1)) == 0);
    CHECK(list.empty());

    // The draw skip: only when every mesh of the stone lost all its triangles.
    CHECK(nothingLeftToDraw(std::vector<long>{0}));
    CHECK(nothingLeftToDraw(std::vector<long>{0, 0, 0}));
    CHECK_FALSE(nothingLeftToDraw(std::vector<long>{0, 3, 0}));   // the stone keeps its sides: it draws
    CHECK_FALSE(nothingLeftToDraw(std::vector<long>{12}));
    CHECK_FALSE(nothingLeftToDraw(std::vector<long>{}));          // no mesh at all is no cut stone: it draws as before
}

TEST_CASE("StoneBase/a stone loaded as a tree keeps its base when a mod ships its shape or textures as a building does (1161)") {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / "mclib/bdactor_type.cpp");
    REQUIRE(in.good());
    const std::string code{std::istreambuf_iterator<char>(in), {}};
    const auto begin = code.find("void TreeAppearanceType::init");
    REQUIRE(begin != std::string::npos);
    const auto end = code.find("TreeAppearanceType::chooseTreeMaker", begin);
    REQUIRE(end != std::string::npos);
    const std::string tree = code.substr(begin, end - begin);
    const auto cut = tree.find("dropStoneBase(");
    REQUIRE(cut != std::string::npos);
    const std::string before = tree.substr(0, cut);
    // Not only the ini: every ASE the tree loads (LODs, damage), the GLB import and the textures count as the user's art.
    CHECK(before.find("userArt |= userBuildingShape(aseFileName)") != std::string::npos);
    CHECK(before.find("userArt |= userBuildingShape(importSourceBase)") != std::string::npos);
    CHECK(before.find("userArt |= userBuildingTextures(") != std::string::npos);
    CHECK(before.rfind("&& !userArt") != std::string::npos);
    CHECK(before.find("isStockStone(fileName) && !userBuildingAsset(") == std::string::npos);
}
