// MODDING-11.1: the glsl-studies 07 sweeping-searchlight beam the fog composite runs under the toy's --beam study07.
// Compiles the shader's own arithmetic (shaders/vulkan/include/beam_study07.slang, C++ half) and pins its shape.
#include "doctest.h"
#include "../../shaders/vulkan/include/beam_study07.slang"
#include <cmath>

using namespace mc2beam07;

namespace {
// The stock searchlight shaft (volumetric_fog.frag.slang lampInScatter, the non-mech branch), for the brightness match.
float stockCone(float across) {
    return std::exp(-1.6f * across * across) * (1.0f - bs7Smooth(1.6f, 2.0f, across));
}
float stockFalloff(float range) {
    return (1.0f - bs7Smooth(0.6f, 1.0f, range)) / (1.0f + 8.0f * range * range);
}
template <class F>
double integrate(F f, double lo, double hi, int n = 4000) {
    const double h = (hi - lo) / n;
    double sum = 0.0;
    for (int i = 0; i < n; ++i) sum += f(static_cast<float>(lo + (i + 0.5) * h));
    return sum * h;
}
}   // namespace

TEST_CASE("beam_study07/cone keeps the study's two lobes in core-width units") {
    CHECK(bs7Cone(0.0f) == doctest::Approx(1.0f));
    CHECK(bs7Cone(1.0f) == doctest::Approx(BS7_OUTER_WEIGHT).epsilon(0.01));   // inner lobe ends at one core width
    CHECK(bs7Cone(1.80f) < 1e-3f);                                             // outer lobe ends inside the 2 x core clip
    CHECK(bs7Cone(2.0f) == 0.0f);
    CHECK(bs7Cone(9.0f) == 0.0f);                                              // clamped: no cosine wrap far off the aim
    float previous = 2.0f;
    for (int i = 0; i <= 200; ++i) {
        const float value = bs7Cone(i * 0.01f);
        CHECK(value <= previous + 1e-6f);
        previous = value;
    }
}

TEST_CASE("beam_study07/falloff is the softened inverse square, 1 at the lamp and 0 at the reach") {
    CHECK(bs7Falloff(0.0f) == doctest::Approx(1.0f));
    CHECK(bs7Falloff(0.25f) == doctest::Approx(0.22f / 1.22f));
    CHECK(bs7Falloff(1.0f) == 0.0f);
    float previous = 2.0f;
    for (int i = 0; i <= 100; ++i) {
        const float value = bs7Falloff(i * 0.01f);
        CHECK(value <= previous);
        previous = value;
    }
}

TEST_CASE("beam_study07/lattice hash matches the GLSL uint arithmetic") {
    CHECK(bs7Lattice(0.0f, 0.0f, 0.0f) == 0.0f);
    CHECK(bs7Lattice(1.0f, 0.0f, 0.0f) == doctest::Approx(0.11978161334991455));
    CHECK(bs7Lattice(0.0f, 1.0f, 0.0f) == doctest::Approx(0.6927619576454163));
    CHECK(bs7Lattice(3.0f, -2.0f, 5.0f) == doctest::Approx(0.6745120882987976));
    CHECK(bs7Lattice(-7.0f, 11.0f, -13.0f) == doctest::Approx(0.05167347192764282));
    CHECK(bs7Grain(3.0f, -2.0f, 5.0f) == doctest::Approx(bs7Lattice(3.0f, -2.0f, 5.0f)));   // value noise hits the lattice at cells
}

TEST_CASE("beam_study07/medium stays within the study's density band around a mean of one") {
    double sum = 0.0;
    float lo = 10.0f, hi = -10.0f;
    int n = 0;
    for (int z = 0; z < 8; ++z)
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 24; ++x) {
                const float d = bs7Density(x * 37.0f - 400.0f, y * 41.0f + 120.0f, z * 23.0f, 2.5f);
                lo = d < lo ? d : lo;
                hi = d > hi ? d : hi;
                sum += d;
                ++n;
            }
    CHECK(lo >= 0.31f / 0.47f - 1e-4f);
    CHECK(hi <= 0.63f / 0.47f + 1e-4f);
    CHECK(sum / n == doctest::Approx(1.0).epsilon(0.08));
    CHECK(bs7Density(10.0f, 20.0f, 30.0f, 0.0f) == bs7Density(10.0f, 20.0f, 30.0f, 0.0f));   // stateless: no history
}

TEST_CASE("beam_study07/side-on brightness matches the stock shaft within 2 %") {
    const double stock = integrate(stockCone, 0.0, 2.0) * integrate(stockFalloff, 0.0, 1.0);
    const double study = BS7_GAIN * integrate(bs7Cone, 0.0, 2.0) * integrate(bs7Falloff, 0.0, 1.0);
    CHECK(study / stock == doctest::Approx(1.0).epsilon(0.02));
}

TEST_CASE("beam_study07/study selection differs from stock and its medium drifts") {
    // A pass-through to the stock Gaussian/falloff must fail numerically, not at compile time.
    CHECK(std::abs(bs7Cone(1.0f) - stockCone(1.0f)) > 0.03f);
    CHECK(std::abs(bs7Falloff(0.25f) - stockFalloff(0.25f)) > 0.4f);
    CHECK(std::abs(bs7Density(10.f, 20.f, 30.f, 0.f) -
                   bs7Density(10.f, 20.f, 30.f, 4.f)) > 0.001f);
}
