// Trigger paths: mclib/math/, mclib/mathfunc.*, 3rdparty/detmath/.
// Golden bits from 100-decimal mpmath 1.3.0, independently rounded to binary32.
#include "math/sim_math.h"
#include "math/sim_fp_state.h"
#include "math/mc2_xform.h"
#include "mathfunc.h"
#include "dstd.h"
#include "doctest.h"
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
TEST_CASE("PI rounds to the float nearest to pi, whichever header defined it") {
    CHECK(std::bit_cast<std::uint32_t>(static_cast<float>(PI)) == 0x40490fdbu);
}
TEST_CASE("sim math portable golden bits") {
    namespace sm = mc2::sim::math;
    struct Row { std::uint32_t x, sine, cosine, arcCosine, arcSine, exponential; };
    constexpr Row rows[] = {
        {0x00000000u, 0x00000000u, 0x3f800000u, 0x3fc90fdbu, 0x00000000u, 0x3f800000u},
        {0x80000000u, 0x80000000u, 0x3f800000u, 0x3fc90fdbu, 0x80000000u, 0x3f800000u},
        {0x3e000000u, 0x3dff5577u, 0x3f7e00abu, 0x3fb9051du, 0x3e0055f0u, 0x3f910b02u},
        {0xbe000000u, 0xbdff5577u, 0x3f7e00abu, 0x3fd91a99u, 0xbe0055f0u, 0x3f61eb51u},
        {0x3f000000u, 0x3ef57744u, 0x3f60a940u, 0x3f860a92u, 0x3f060a92u, 0x3fd3094cu},
        {0xbf000000u, 0xbef57744u, 0x3f60a940u, 0x40060a92u, 0xbf060a92u, 0x3f1b4598u},
        {0x3f7fffffu, 0x3f576aa4u, 0x3f0a5141u, 0x39b504f3u, 0x3fc9048au, 0x402df854u},
        {0xbf7fffffu, 0xbf576aa4u, 0x3f0a5141u, 0x40490a32u, 0xbfc9048au, 0x3ebc5ab2u},
        {0x3f800000u, 0x3f576aa4u, 0x3f0a5140u, 0x00000000u, 0x3fc90fdbu, 0x402df854u},
        {0xbf800000u, 0xbf576aa4u, 0x3f0a5140u, 0x40490fdbu, 0xbfc90fdbu, 0x3ebc5ab2u},
        {0xbf7f504fu, 0xbf570b85u, 0x3f0ae4f7u, 0x40445fe4u, 0xbfbfafeeu, 0x3ebcdc22u},
    };
    for (const auto& r : rows) {
        const float x = std::bit_cast<float>(r.x);
        CAPTURE(r.x);
        CHECK(std::bit_cast<std::uint32_t>(sm::sin(x)) == r.sine);
        CHECK(std::bit_cast<std::uint32_t>(sm::cos(x)) == r.cosine);
        CHECK(std::bit_cast<std::uint32_t>(sm::acos(x)) == r.arcCosine);
        CHECK(std::bit_cast<std::uint32_t>(sm::asin(x)) == r.arcSine);
        CHECK(std::bit_cast<std::uint32_t>(sm::exp(x)) == r.exponential);
    }
    struct Binary { float a, b; std::uint32_t angle, power; };
    constexpr Binary binary[] = {
        {0.125f, 0.5f, 0x3e7adbb0u, 0x3eb504f3u},
        {0.5f, 0.125f, 0x3fa9b465u, 0x3f6ac0c7u},
        {1.0f, 1.0f, 0x3f490fdbu, 0x3f800000u},
        {1.0f, -1.0f, 0x4016cbe4u, 0x3f800000u},
        {-1.0f, -1.0f, 0xc016cbe4u, 0xbf800000u},
        {-1.0f, 1.0f, 0xbf490fdbu, 0xbf800000u},
        {2.0f, 3.0f, 0x3f168757u, 0x41000000u},
        {10.0f, 0.10000000149011612f, 0x3fc7c82fu, 0x3fa12478u},
    };
    for (const auto& r : binary) {
        CHECK(std::bit_cast<std::uint32_t>(sm::atan2(r.a, r.b)) == r.angle);
        CHECK(std::bit_cast<std::uint32_t>(sm::pow(r.a, r.b)) == r.power);
    }
    struct Trig { std::uint32_t x, sine, cosine; };
    constexpr Trig trig[] = {
        {0x00000001u, 0x00000001u, 0x3f800000u},
        {0x80000001u, 0x80000001u, 0x3f800000u},
        {0x3fc90fdbu, 0x3f800000u, 0xb33bbd2eu},
        {0x40490fdbu, 0xb3bbbd2eu, 0xbf800000u},
        {0x4116cbe4u, 0xb2ccde2eu, 0xbf800000u},
        {0x49800000u, 0x3ea93666u, 0x3f719d6du},
        {0x4f000001u, 0xbe4bc111u, 0xbf7ae188u},
        {0x7f7fffffu, 0xbf0599b3u, 0x3f5a5f96u},
    };
    for (const auto& r : trig) {
        const float x = std::bit_cast<float>(r.x);
        CHECK(std::bit_cast<std::uint32_t>(sm::sin(x)) == r.sine);
        CHECK(std::bit_cast<std::uint32_t>(sm::cos(x)) == r.cosine);
    }
    CHECK(std::bit_cast<std::uint32_t>(sm::acos(2.0f)) == 0x7fc00000u);
    CHECK(std::bit_cast<std::uint32_t>(sm::pow(-2.0f, 0.5f)) == 0x7fc00000u);
    CHECK(std::bit_cast<std::uint32_t>(sm::atan2(-0.0f, 1.0f)) == 0x80000000u);
}

TEST_CASE("sim math gameplay call sites") {
    const auto bits = [](float x) { return std::bit_cast<std::uint32_t>(x); };
    const auto value = [](std::uint32_t x) { return std::bit_cast<float>(x); };
    CHECK(bits(my_acos(value(0xbf7f504fu))) == 0x40445fe4u);
    CHECK(bits(my_acos(1.000001f)) == 0u);
    CHECK(bits(my_acos(-1.000001f)) == 0x40490fdbu);
    // Payload canonicalization also detects a host-libm fallback when finite bits agree.
    CHECK(bits(my_acos(value(0x7fc12345u))) == 0x7fc00000u);
    CHECK(bits(mc2_atan2(value(0x7fc12345u), 1.0f)) == 0x7fc00000u);
    // atan's previously uncovered [19/16,39/16) reduction branch, including edges.
    for (const auto& r : std::array<std::pair<float, std::uint32_t>, 4>{{
             {19.0f/16.0f, 0x3f5ef387u}, {1.5f, 0x3f7b985fu},
             {2.0f, 0x3f8db70du}, {value(0x401bffffu), 0x3f973ab9u}}}) {
        CHECK(bits(mc2::sim::math::atan2(r.first, 1.0f)) == r.second);
        CHECK(bits(mc2_atan2(r.first, 1.0f)) == r.second);
    }
    CHECK(bits(mc2_atan2(-1.0f, 0.0f)) == bits(1.570796f));
    // Independent mpmath sine/cosine bits; this input differs from MSVC sinf.
    const float angle = value(0x3f476c8bu), sine = value(0x3f33db81u), cosine = value(0x3f362c7fu);
    for (int axis = 0; axis < 3; ++axis) {
        mc2::math::Euler e;
        e[axis] = angle;
        glm::mat4 reference(1.0f);
        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
        reference[a][a] = reference[b][b] = cosine;
        reference[b][a] = sine;
        reference[a][b] = -sine;
        const auto expected = mc2::math::quatFromRotation(reference);
        const auto actual = mc2::math::quatFromEulerSim(e);
        for (int component = 0; component < 4; ++component)
            CHECK(bits(actual[component]) == bits(expected[component]));
    }
    glm::vec3 v(0.0f, 1.0f, 7.0f);
    Stuff::Vector2DOf<float> v2;
    v2.x = 0.0f; v2.y = 1.0f;
    const float degrees = angle / DEGREES_TO_RADS;
    REQUIRE(bits(degrees * DEGREES_TO_RADS) == bits(angle));
    Rotate(v, degrees);
    Rotate(v2, degrees);
    CHECK(bits(v.x) == bits(sine)); CHECK(bits(v.y) == bits(cosine));
    CHECK(v.z == 7.0f);
    CHECK(bits(v2.x) == bits(sine)); CHECK(bits(v2.y) == bits(cosine));
}

// C03 (review 2b L2): the step puts the floating-point state back, whatever another program left behind.
TEST_CASE("sim fp state: the step entry restores round-to-nearest and gradual underflow, and says when it had to") {
    mc2::sim::math::pinSimFpState();                // whatever an earlier case left
    CHECK_FALSE(mc2::sim::math::pinSimFpState());   // the default state needs no change
#if defined(__SSE2__) || defined(_M_X64)
    for (const unsigned int spoiled : {0x2000u, 0x4000u, 0x6000u, 0x8000u, 0x0040u, 0x8040u}) {   // round down, up, toward zero, FZ, DAZ, both
        CAPTURE(spoiled);
        _mm_setcsr(0x1F80u | spoiled);
        CHECK(mc2::sim::math::pinSimFpState());
        CHECK((_mm_getcsr() & ~0x3Fu) == 0x1F80u);
        CHECK_FALSE(mc2::sim::math::pinSimFpState());
    }
#else
    std::fesetround(FE_UPWARD);
    CHECK(mc2::sim::math::pinSimFpState());
    CHECK(std::fegetround() == FE_TONEAREST);
#endif
    volatile float one = 1.0f, three = 3.0f;
    CHECK(std::bit_cast<std::uint32_t>(one / three) == 0x3eaaaaabu);   // nearest, not 0x3eaaaaaa
}
TEST_CASE("truncI32 gives one answer on every processor") {
    namespace sm = mc2::sim::math;
    constexpr std::int32_t lo = INT32_MIN;
    const volatile float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const volatile float big = 3e9f, p31 = 2147483648.0f, top = 2147483520.0f, m31 = -2147483648.0f, f99 = 0.99f;
    CHECK(sm::truncI32(nan) == lo);
    CHECK(sm::truncI32(inf) == lo);
    CHECK(sm::truncI32(-inf) == lo);
    CHECK(sm::truncI32(big) == lo);
    CHECK(sm::truncI32(-big) == lo);
    CHECK(sm::truncI32(p31) == lo);
    CHECK(sm::truncI32(top) == 2147483520);
    CHECK(sm::truncI32(m31) == lo);
    CHECK(sm::truncI32(f99) == 0);
    CHECK(sm::truncI32(-f99) == 0);
    const volatile double dnan = std::numeric_limits<double>::quiet_NaN(), dbig = 3e9, dp31 = 2147483648.0;
    const volatile double dtop = 2147483647.99, dlow = -2147483648.99, dbelow = -2147483649.0;
    CHECK(sm::truncI32(dnan) == lo);
    CHECK(sm::truncI32(dbig) == lo);
    CHECK(sm::truncI32(-dbig) == lo);
    CHECK(sm::truncI32(dp31) == lo);
    CHECK(sm::truncI32(dtop) == INT32_MAX);
    CHECK(sm::truncI32(dlow) == lo);
    CHECK(sm::truncI32(dbelow) == lo);
    for (int i = -500; i < 500; ++i) {
        const volatile float v = static_cast<float>(i) * 1234.567f;
        CHECK(sm::truncI32(v) == static_cast<std::int32_t>(static_cast<float>(i) * 1234.567f));
    }
}
TEST_CASE("float2long of an out-of-range value is INT32_MIN") {
    const volatile float big = 3e9f;
    CHECK(float2long(big) == INT32_MIN);
}
