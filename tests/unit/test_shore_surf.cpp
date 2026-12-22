// WATER-SHORE-REDO 958 (shore variety 5): the per-wave envelopes of shore_surf.slang are continuous. A wave ends at u = 1 where the next one
// begins at u = 0; an envelope that differs there jumps on screen every 7.3 s. This compiles the shader's own code, not a copy of it.
#include "doctest.h"
#include "../../shaders/include/water_reactive.hglsl"   // gs_noise2, gs_hash
#include <algorithm>
#include <array>
#include <cmath>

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
inline float dot(float2 a, float2 b) { return a.x * b.x + a.y * b.y; }
inline float length(float2 a) { return std::sqrt(dot(a, a)); }
inline float2 normalize(float2 a) { return a / length(a); }
inline float exp(float x) { return std::exp(x); }
inline float sin(float x) { return std::sin(x); }
inline float cos(float x) { return std::cos(x); }
inline float abs(float x) { return std::fabs(x); }
inline float floor(float x) { return std::floor(x); }
inline float max(float a, float b) { return std::fmax(a, b); }
inline float min(float a, float b) { return std::fmin(a, b); }
inline float saturate(float x) { return min(max(x, 0.0f), 1.0f); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothstep(float a, float b, float x) { const float t = saturate((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
inline float gs_noise2(float2 p) { return mc2::waterreactive::gs_noise2(glm::vec2(p.x, p.y)); }
inline float gs_hash(float2 p) { return mc2::waterreactive::gs_hash(glm::vec2(p.x, p.y)); }
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4244 4305 4505 4456)   // double literals into float: the shader has no suffixes
#endif
#include "../../shaders/vulkan/include/shore_surf.slang"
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
        w.dir = dir; w.expo = expo;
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
            for (const Jump& j : {jumps(1.0f, float2(0.0f, 1.0f), 1.0f, [&](const SurfWave& w) { return crest(w).cover; }),
                                  jumps(1.0f, float2(0.0f, 1.0f), 1.0f, [&](const SurfWave& w) { return crest(w).fresh; }),
                                  jumps(1.0f, float2(0.0f, 1.0f), 1.0f, [&](const SurfWave& w) { return crest(w).slope; })}) {
                CAPTURE(j.wrap); CAPTURE(j.step);
                CHECK(j.wrap < kWrap);
                CHECK(j.step < kStep);
            }
        }
    }
}

TEST_CASE("ShoreSurf/film, lip, lace and wet sand go over from wave to wave without a jump") {
    using namespace shoresurf;
    Jump film, edge, lace, wet;
    const auto take = [](Jump& worst, const Jump& j) { worst.step = std::max(worst.step, j.step); worst.wrap = std::max(worst.wrap, j.wrap); worst.highest = std::max(worst.highest, j.highest); };
    for (int wave = 2; wave < 12; ++wave)
        for (int place = 0; place < 5; ++place)
            for (const float z : {0.0f, 0.05f, 0.3f, 1.0f, 2.0f, 3.0f, 4.5f, 6.0f})
                for (const float soft : {0.02f, 0.1f, 0.4f}) {
                    const float2 at(137.0f * static_cast<float>(place), -61.0f * static_cast<float>(place));
                    const auto n = static_cast<float>(wave);
                    const float2 dir(0.0f, 1.0f);
                    take(film, jumps(n, dir, 1.0f, [&](const SurfWave& w) { return ssSand(at, w, z, 0.0f, soft).film; }));
                    take(edge, jumps(n, dir, 1.0f, [&](const SurfWave& w) { return ssSand(at, w, z, 0.0f, soft).edge; }));
                    take(lace, jumps(n, dir, 1.0f, [&](const SurfWave& w) { return ssSand(at, w, z, 0.0f, soft).lace; }));
                    take(wet, jumps(n, dir, 1.0f, [&](const SurfWave& w) { return ssSand(at, w, z, 0.0f, soft).wet; }));
                }
    CAPTURE(film.wrap); CAPTURE(edge.wrap); CAPTURE(lace.wrap); CAPTURE(wet.wrap); CAPTURE(film.step); CAPTURE(edge.step); CAPTURE(lace.step); CAPTURE(wet.step);
    CHECK(film.wrap < kWrap); CHECK(edge.wrap < kWrap); CHECK(lace.wrap < kWrap); CHECK(wet.wrap < kWrap);
    // The lip runs up the sand 1 to 3 wu in a second, so a fixed point sees it come in a few hundredths of a period: no jump, but fast.
    CHECK(film.step < 0.1f); CHECK(edge.step < 0.1f); CHECK(lace.step < 0.1f); CHECK(wet.step < 0.1f);
    CHECK(film.highest > 0.9f); CHECK(edge.highest > 0.5f); CHECK(lace.highest > 0.2f); CHECK(wet.highest > 0.9f);
}
