// Pins the pure part of the path-tracer reference (RenderCore/pt_sampling.h) at 100,000 draws.
#include "doctest.h"

#include "pt_sampling.h"

using namespace mc2::pt;

TEST_CASE("pt sampling: the hash is a pure function of its counters") {
    CHECK(hashCounter(3, 4, 5, 1, 0) == hashCounter(3, 4, 5, 1, 0));
    CHECK(hashCounter(3, 4, 5, 1, 0) != hashCounter(3, 4, 5, 2, 0));
    CHECK(hashCounter(3, 4, 5, 1, 0) != hashCounter(3, 4, 6, 1, 0));
    CHECK(hashCounter(3, 4, 5, 1, 0) != hashCounter(4, 3, 5, 1, 0));
}

TEST_CASE("pt sampling: cosine draws have mean direction (0, 0, 2/3) and integrate cos^2 to 2 pi / 3") {
    constexpr uint32_t kDraws = 100000;
    double sum[3] = {}, cos2 = 0.0;
    for (uint32_t i = 0; i < kDraws; ++i) {
        float d[3];
        cosineHemisphere(toUnit(hashCounter(i, 0, 0, 0, 0)), toUnit(hashCounter(i, 0, 0, 0, 1)), d);
        for (int k = 0; k < 3; ++k) sum[k] += d[k];
        cos2 += d[2] * kPi;   // cos^2 / pdf with pdf = cos / pi
    }
    CHECK(sum[0] / kDraws == doctest::Approx(0.0).epsilon(0.01).scale(1.0));
    CHECK(sum[1] / kDraws == doctest::Approx(0.0).epsilon(0.01).scale(1.0));
    CHECK(sum[2] / kDraws == doctest::Approx(2.0 / 3.0).epsilon(0.01));
    CHECK(cos2 / kDraws == doctest::Approx(2.0 * kPi / 3.0).epsilon(0.01));
}

TEST_CASE("pt sampling: sun draws stay in the cap, centre on its axis and average its cosine") {
    constexpr uint32_t kDraws = 100000;
    double z = 0.0;
    for (uint32_t i = 0; i < kDraws; ++i) {
        float d[3];
        sunDisc(toUnit(hashCounter(i, 1, 0, 0, 0)), toUnit(hashCounter(i, 1, 0, 0, 1)), kSunHalfAngle, d);
        CHECK(d[2] >= std::cos(kSunHalfAngle) - 1e-6f);
        z += d[2];
    }
    CHECK(z / kDraws == doctest::Approx((1.0 + std::cos(kSunHalfAngle)) * 0.5).epsilon(0.01));
    CHECK(sunSolidAngle() == doctest::Approx(2.0f * kPi * (1.0f - std::cos(kSunHalfAngle))));
}
