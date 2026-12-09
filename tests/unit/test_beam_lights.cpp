#include "doctest.h"
#include "../../GameOS/gameos/beam_lights.h"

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
