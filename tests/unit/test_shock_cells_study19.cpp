// tests/unit/test_shock_cells_study19.cpp
//
// MODDING-11.2: the toy engine plume's port of glsl-studies volumes/lib/19_shock_cells.glsl (+ the 00_common
// span/envelope/segment weight and the components.glsl march), tools/toy_scene/shock_cells_study19.h.
// Pinned values come from an independent float64 re-implementation written from the GLSL (draft 1217c),
// so a drift from "their version" fails here before any capture.
#include "doctest.h"
#include "../../tools/toy_scene/shock_cells_study19.h"

namespace {
void checkVec(const glm::vec3& got, double x, double y, double z, double eps = 2e-3) {
    CHECK(got.x == doctest::Approx(x).epsilon(eps));
    CHECK(got.y == doctest::Approx(y).epsilon(eps));
    CHECK(got.z == doctest::Approx(z).epsilon(eps));
}
}  // namespace

TEST_CASE("study19 optics matches the GLSL reference on and off the jet axis") {
    // On the axis at jet x = .5 (p.x = -.74, y on the sagging centreline), t = 0: the blue core.
    const auto onAxis = study19::optics({-0.74f, 0.05f + 0.018f * 0.25f, 0.f}, std::sin(0.f));
    checkVec(onAxis.extinction, 0.4, 0.4, 0.4);
    checkVec(onAxis.emission, 0.18004823, 0.52002274, 2.6000124);
    // Off axis (r ~ .1) at t = 1.3: the diamond ring adds the orange-white shock emission.
    const auto ring = study19::optics({-0.74f, 0.0545f, 0.1f}, std::sin(0.9f * 1.3f));
    checkVec(ring.extinction, 0.29915236, 0.29915236, 0.29915236);
    checkVec(ring.emission, 1.41882873, 0.99431144, 2.27471583);
    // Past the support (jet x > 2.78) there is no medium at all.
    const auto past = study19::optics({1.6f, 0.1f, 0.f}, 0.f);
    checkVec(past.emission, 0, 0, 0);
    checkVec(past.extinction, 0, 0, 0);
}

TEST_CASE("study19 march matches the GLSL reference (64 steps, emission + transmittance)") {
    const auto perp = study19::march({-0.74f, 0.0545f, -3.f}, {0.f, 0.f, 1.f}, 0.f);
    checkVec(perp.glow, 0.39340832, 0.31161173, 0.84148326);
    checkVec(perp.transmittance, 0.88404010, 0.88404010, 0.88404010);
    const auto later = study19::march({-0.04f, 0.0759f, -3.f}, {0.f, 0.f, 1.f}, 2.f);
    checkVec(later.glow, 0.27330019, 0.26768709, 0.88511744);
    checkVec(later.transmittance, 0.87236783, 0.87236783, 0.87236783);
    const float s = 1.f / std::sqrt(2.f);
    const auto grazing = study19::march({-3.f, 0.3f, -2.f}, {s, 0.f, s}, 0.5f);
    checkVec(grazing.glow, 0.00563185, 0.01626978, 0.08134891, 5e-3);
}

TEST_CASE("study19 march: a ray that misses the domain adds nothing; results are deterministic") {
    const auto miss = study19::march({0.f, 5.f, 0.f}, {1.f, 0.f, 0.f}, 0.f);
    checkVec(miss.glow, 0, 0, 0);
    checkVec(miss.transmittance, 1, 1, 1);
    const auto a = study19::march({-0.74f, 0.0545f, -3.f}, {0.f, 0.f, 1.f}, 3.7f);
    const auto b = study19::march({-0.74f, 0.0545f, -3.f}, {0.f, 0.f, 1.f}, 3.7f);
    CHECK(a.glow == b.glow);
    CHECK(a.transmittance == b.transmittance);
}

TEST_CASE("study19 segment weight keeps the vacuum limit continuous and display stays in 0..1") {
    const glm::vec3 below = study19::segmentWeight(glm::vec3(0.0019f), 1.f), above = study19::segmentWeight(glm::vec3(0.0021f), 1.f);
    CHECK(below.x == doctest::Approx(above.x).epsilon(1e-3));
    CHECK(study19::segmentWeight(glm::vec3(0.f), 0.25f).x == doctest::Approx(0.25f));
    const glm::vec3 d0 = study19::display(glm::vec3(0.f)), dBig = study19::display(glm::vec3(1e6f));
    checkVec(d0, 0, 0, 0);
    CHECK(dBig.x <= 1.f);
    CHECK(dBig.x == doctest::Approx(1.f).epsilon(1e-3));
}
