#include "doctest.h"
#include "../../GameOS/gameos/beam_lights.h"
#include <cstring>

using namespace mc2::beam_lights;
namespace { bool visible(const float*) { return true; } }

TEST_CASE("beam lights space samples along the segment and keep beam color") {
    Pool pool;
    pool.add({{0, 0, 20}, {220, 0, 20}, 0xff0000, 1, false}, visible);
    REQUIRE(pool.count == 8);   // 220 units at <= 28 apart: overlapping samples, one continuous glow
    for (unsigned i = 0; i < pool.count; ++i) {
        CHECK(pool.lights[i].position[0] == doctest::Approx(13.75f + 27.5f * i));
        CHECK(pool.lights[i].position[2] == 20);
        CHECK(pool.lights[i].color[0] == doctest::Approx(0.12 * 27.5 / 55.0));
        CHECK(pool.lights[i].color[1] == 0);
        CHECK(pool.lights[i].color[2] == 0);
    }
}

TEST_CASE("beam lights merge nearby samples, cap a frame, reject offscreen lights") {
    Pool pool;
    const Segment beam{{0, 0, 0}, {220, 0, 0}, 0x00ff00, 1, false};
    pool.add(beam, visible);
    pool.add(beam, visible);
    CHECK(pool.count == 8);
    CHECK(pool.lights[0].color[1] == doctest::Approx(0.12 * 27.5 / 55.0));
    pool.add(beam, [](const float*) { return false; });
    CHECK(pool.count == 8);
    for (unsigned j = 1; j < 100; ++j) {
        auto next = beam;
        next.start[1] = next.end[1] = j * 100.0f;
        pool.add(next, visible);
    }
    CHECK(pool.count == kBudget);
}

TEST_CASE("beam lights fade out with lifetime and impact is short brighter and at endpoint") {
    Pool pool;
    pool.add({{0, 0, 0}, {100, 0, 0}, 0x80c0ff, 0.08f, true}, visible);
    REQUIRE(pool.count == 1);
    CHECK(pool.lights[0].position[0] == 100);
    CHECK(pool.lights[0].color[2] == doctest::Approx(0.15));
    Pool full;
    full.add({{0, 0, 0}, {100, 0, 0}, 0x80c0ff, 0.16f, true}, visible);
    CHECK(full.lights[0].color[2] == doctest::Approx(0.30));
    Pool expired;
    for (float remaining : {0.0f, -0.1f})
        expired.add({{0, 0, 0}, {100, 0, 0}, 0xffffff, remaining, false}, visible);
    CHECK(expired.count == 0);
    Pool faded;
    faded.add({{0, 0, 0}, {100, 0, 0}, 0x0000ff, 0.08f, false}, visible);
    CHECK(faded.lights[0].color[2] == doctest::Approx(0.12 * 0.5 * 25.0 / 55.0));   // 100 units: 4 samples 25 apart
}

TEST_CASE("beam light gain scales radiance only and defaults to the original strength") {
    Pool base, boosted;
    base.add({{0, 0, 20}, {220, 0, 20}, 0xff0000, 1, false}, visible);
    boosted.add({{0, 0, 20}, {220, 0, 20}, 0xff0000, 1, false, 1.5f}, visible);
    REQUIRE(base.count == boosted.count);
    for (unsigned i = 0; i < base.count; ++i) {
        CHECK(boosted.lights[i].color[0] == doctest::Approx(base.lights[i].color[0] * 1.5f));
        CHECK(boosted.lights[i].farDistance == base.lights[i].farDistance);
    }
}

TEST_CASE("a 12-mech fight of long beams plus impacts fits the budget") {
    Pool pool;
    for (unsigned m = 0; m < 12; ++m) {
        pool.add({{0, m * 90.0f, 20}, {400, m * 90.0f, 20}, 0xff0000, 1, false}, visible);
        pool.add({{0, m * 90.0f, 20}, {400, m * 90.0f, 20}, 0xff0000, 1, true}, visible);
    }
    CHECK(pool.count == 12 * (15 + 1));   // 400 wu at <= 28 apart: 15 samples plus the impact
    CHECK(pool.count <= kBudget);
}

TEST_CASE("a 600 wu beam keeps its sample spacing inside the light radius") {
    Pool pool;
    pool.add({{0, 0, 20}, {600, 0, 20}, 0xff0000, 1, false}, visible);
    REQUIRE(pool.count > 0);
    CHECK(pool.count <= kMaxSamples);
    CHECK(600.0f / pool.count <= 28.0f);
}

TEST_CASE("samples beyond the distance cull are dropped per sample") {
    Pool pool;
    pool.add({{0, 0, 20}, {2400, 0, 20}, 0xff0000, 1, false}, [](const float* p) { return p[0] <= 1800.0f; });
    REQUIRE(pool.count > 0);
    for (unsigned i = 0; i < pool.count; ++i) CHECK(pool.lights[i].position[0] <= 1800.0f);
}

TEST_CASE("BeamLighting off keeps the legacy caps") {
    Pool pool;
    pool.budget = kLegacyBudget;
    pool.maxSamples = kLegacyMaxSamples;
    pool.add({{0, 0, 20}, {600, 0, 20}, 0xff0000, 1, false}, visible);
    CHECK(pool.count == kLegacyMaxSamples);
    for (unsigned j = 1; j < 100; ++j) pool.add({{0, j * 100.0f, 20}, {400, j * 100.0f, 20}, 0xff0000, 1, false}, visible);
    CHECK(pool.count == kLegacyBudget);
}

// LIGHTING-21 verify-and-close: BeamLighting OFF must be the pre-feature beam light exactly. LegacyPool below is the Pool of
// 18709858a1 (the parent of 0d67cd8d7a, before the BeamLighting option), frozen verbatim apart from its name: kBudget 32 and
// kMaxSamples 10 were compile-time constants then. Never edit it to follow beam_lights.h; it is the reference the option's OFF
// path is held to. The remaining pre-feature input was the night gain: tuning beamNightLightScale, default 2.0 then (4.0 now);
// OFF hard-codes kLegacyGain.
namespace legacy_1870 {
inline constexpr unsigned kBudget = 32;
inline constexpr unsigned kMaxSamples = 10;
inline constexpr float kImpactDuration = 0.16f;
inline constexpr float kSampleSpacing = 28.0f;
inline constexpr float kRefSpacing = 55.0f;
inline constexpr float kMergeRadius = 10.0f;

class Pool {
public:
    std::array<gos_terrain_lighting::GpuTerrainLight, kBudget> lights{};
    unsigned count = 0;

    template<class Visible>
    void add(const Segment& beam, Visible visible) {
        const float fade = std::clamp(beam.remaining / kImpactDuration, 0.0f, 1.0f);
        if (!(fade > 0)) return;
        float length2 = 0;
        for (unsigned a = 0; a < 3; ++a) {
            const float d = beam.end[a] - beam.start[a];
            length2 += d * d;
        }
        if (!std::isfinite(length2)) return;
        const unsigned n = beam.impact ? 1u : static_cast<unsigned>(
            std::clamp(std::ceil(std::sqrt(length2) / (kSampleSpacing * beam.radius)), 1.0f, static_cast<float>(kMaxSamples)));
        const float spacing = beam.impact ? 1.0f : std::sqrt(length2) / n;
        const float share = beam.impact ? 1.0f : std::min(1.0f, spacing / (kRefSpacing * beam.radius));
        for (unsigned i = 0; i < n; ++i) {
            gos_terrain_lighting::GpuTerrainLight light{};
            const float t = beam.impact ? 1.0f : (i + 0.5f) / n;
            for (unsigned a = 0; a < 3; ++a)
                light.position[a] = beam.start[a] + (beam.end[a] - beam.start[a]) * t;
            if (!visible(light.position)) continue;
            light.lightType = 1;
            light.closeDistance = 8.0f * std::min(1.0f, beam.radius);
            light.farDistance = (beam.impact ? 85.0f : 70.0f) * beam.radius;
            light.oneOverDistance = 1.0f / (light.farDistance - light.closeDistance);
            const float strength = (beam.impact ? 0.30f : 0.12f) * fade * share * beam.gain;
            for (unsigned a = 0; a < 3; ++a)
                light.color[a] = ((beam.rgb >> (16 - 8 * a)) & 255u) / 255.0f * strength;
            light.intensity = 1.0f;
            bool merged = false;
            for (unsigned j = 0; j < count; ++j) {
                auto& old = lights[j];
                float d2 = 0;
                for (unsigned a = 0; a < 3; ++a) {
                    const float d = old.position[a] - light.position[a];
                    d2 += d * d;
                }
                if (d2 > kMergeRadius * kMergeRadius) continue;
                for (unsigned a = 0; a < 3; ++a)
                    old.color[a] = std::max(old.color[a], light.color[a]);
                old.farDistance = std::max(old.farDistance, light.farDistance);
                old.oneOverDistance = 1.0f / (old.farDistance - old.closeDistance);
                merged = true;
                break;
            }
            if (!merged && count < kBudget) lights[count++] = light;
        }
    }
};
} // namespace legacy_1870

namespace {
// Deterministic corpus: a small LCG so every platform draws the same beams.
struct Lcg {
    uint32_t s;
    float unit() { s = s * 1664525u + 1013904223u; return (s >> 8) * (1.0f / 16777216.0f); }
    float range(float lo, float hi) { return lo + (hi - lo) * unit(); }
};

Segment randomBeam(Lcg& r, bool night) {
    Segment b;
    const float x = r.range(-4000, 4000), y = r.range(-4000, 4000), z = r.range(0, 300);
    b.start = {x, y, z};
    const float len = r.unit() < 0.1f ? r.range(0, 4) : r.range(20, 700);   // a few degenerate beams
    const float ang = r.range(0, 6.2831853f);
    b.end = {x + len * std::cos(ang), y + len * std::sin(ang), z + r.range(-40, 40)};
    if (r.unit() < 0.15f) b.end = b.start;                                    // impact-style point segments
    b.rgb = static_cast<uint32_t>(r.unit() * 16777215.0f);
    b.remaining = r.range(-0.05f, 0.4f);                                       // includes expired and full-strength beams
    b.impact = r.unit() < 0.4f;
    b.radius = 1.0f;                                                           // the historical Segment had no radius field
    b.gain = night ? kLegacyGain : 1.0f;
    return b;
}

bool sameBits(const gos_terrain_lighting::GpuTerrainLight& a, const gos_terrain_lighting::GpuTerrainLight& b) {
    return std::memcmp(&a, &b, sizeof a) == 0;
}
} // namespace

TEST_CASE("LIGHTING-21: BeamLighting off is bit-identical to the pre-feature beam light pool") {
    REQUIRE(kLegacyBudget == legacy_1870::kBudget);
    REQUIRE(kLegacyMaxSamples == legacy_1870::kMaxSamples);
    REQUIRE(kLegacyGain == 2.0f);   // the pre-feature beamNightLightScale default
    unsigned frames = 0, lights = 0, saturated = 0;
    for (uint32_t seed = 1; seed <= 400; ++seed) {
        Lcg r{seed};
        const bool night = seed % 2 == 0;
        // Half the frames cull like the legacy screen test would (a window around the eye), half see everything.
        const float cx = r.range(-3000, 3000), cy = r.range(-3000, 3000);
        const bool cull = seed % 4 < 2;
        const auto visible = [&](const float* p) { return !cull || (std::fabs(p[0] - cx) < 1500 && std::fabs(p[1] - cy) < 900); };
        Pool now;
        now.budget = kLegacyBudget;
        now.maxSamples = kLegacyMaxSamples;
        legacy_1870::Pool then;
        const unsigned beams = 1 + static_cast<unsigned>(r.unit() * 24);
        for (unsigned i = 0; i < beams; ++i) {
            const Segment beam = randomBeam(r, night);
            now.add(beam, visible);
            then.add(beam, visible);
            // A second beam a few units off (a re-fire or a twin weapon), other color and age: its samples merge into the first's.
            Segment twin = beam;
            const float dx = r.range(0, 8);
            twin.start[0] += dx;
            twin.end[0] += dx;
            twin.rgb = static_cast<uint32_t>(r.unit() * 16777215.0f);
            twin.remaining = r.range(0.0f, 0.3f);
            now.add(twin, visible);
            then.add(twin, visible);
        }
        REQUIRE(now.count == then.count);
        for (unsigned i = 0; i < then.count; ++i) REQUIRE(sameBits(now.lights[i], then.lights[i]));
        ++frames;
        lights += then.count;
        saturated += then.count == legacy_1870::kBudget;
    }
    CHECK(frames == 400);
    CHECK(lights > 2000);     // the corpus is not trivially empty
    CHECK(saturated > 20);    // and overflows the 32-light budget often enough to test the cap
}

TEST_CASE("LIGHTING-21: BeamLighting on differs from the legacy pool (the identity test can fail)") {
    Pool now;   // default caps: the option's ON path
    legacy_1870::Pool then;
    const Segment beam{{0, 0, 20}, {600, 0, 20}, 0xff0000, 1, false};
    now.add(beam, visible);
    then.add(beam, visible);
    CHECK(now.count != then.count);
}
