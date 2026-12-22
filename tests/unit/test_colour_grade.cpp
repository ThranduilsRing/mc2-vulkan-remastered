#include "doctest.h"
#include <cstring>
#include "colour_grade.h"

namespace cg = colour_grade;

static bool sameBits(const cg::Settings& a, const cg::Settings& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

TEST_CASE("colour grade/value 0 is exactly neutral at every weight") {
    for (float w : {0.0f, 0.3f, 1.0f, 2.0f}) CHECK(sameBits(cg::settings(0, w), cg::kNeutral));
}

TEST_CASE("colour grade/weight 0 is exactly neutral for every value") {
    for (int v = 0; v <= 3; ++v) CHECK(sameBits(cg::settings(v, 0.0f), cg::kNeutral));
    CHECK(sameBits(cg::settings(2, -1.0f), cg::kNeutral));
    CHECK(sameBits(cg::settings(9, 1.0f), cg::kNeutral));
}

TEST_CASE("colour grade/presets at full day weight") {
    const auto p1 = cg::settings(1, 1.0f);
    CHECK(p1.tintScale == doctest::Approx(0.25f));
    CHECK(p1.skyEncode == 1.0f);
    CHECK(p1.gain[0] == 1.0f);
    const auto p2 = cg::settings(2, 1.0f);
    CHECK(p2.tintScale == doctest::Approx(0.25f));
    CHECK(p2.gain[0] == doctest::Approx(1.02f)); CHECK(p2.gain[1] == doctest::Approx(1.00f)); CHECK(p2.gain[2] == doctest::Approx(0.98f));
    CHECK(p2.highlights[0] == doctest::Approx(1.02f)); CHECK(p2.highlights[2] == doctest::Approx(0.97f));
    CHECK(p2.shadows[0] == 1.0f);
    const auto p3 = cg::settings(3, 1.0f);
    CHECK(p3.tintScale == 0.0f);
    CHECK(p3.skyEncode == 1.0f);
}

TEST_CASE("colour grade/dusk weight lerps from neutral") {
    const auto s = cg::settings(3, 0.5f);
    CHECK(s.tintScale == doctest::Approx(0.5f));
    CHECK(s.skyEncode == doctest::Approx(0.5f));
}

TEST_CASE("colour grade/latch: neutral until captured, captures once, reset re-arms") {
    cg::reset();
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    cg::capture(3, 1.0f);
    CHECK(cg::latched().tintScale == 0.0f);
    cg::capture(1, 1.0f);                       // a later publish in the same mission changes nothing
    CHECK(cg::latched().tintScale == 0.0f);
    cg::reset();                                // next mission load
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    cg::capture(2, 0.0f);                       // night mission: neutral whatever the option says
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    cg::reset();
    cg::capture(1, 1.0f);                       // same mission reloaded with a changed option
    CHECK(cg::latched().tintScale == doctest::Approx(0.25f));
}

TEST_CASE("colour grade/a biome mission is exempt from the tint scale, and the exemption is per call") {
    cg::reset(); cg::capture(3, 1.0f);
    CHECK(cg::effectiveTintScale(true) == 1.0f);
    CHECK(cg::effectiveTintScale(false) == 0.0f);
    cg::reset();
}
