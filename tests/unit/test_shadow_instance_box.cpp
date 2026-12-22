// Shadow bake instance bounds: the transformed box of a type under an instance matrix (no array view of Vec3 members).
#include "doctest.h"

#include "shadow_instance_box.h"

using namespace mc2vk::shadow_bake_detail;

TEST_CASE("instance box: identity transform maps the box through MC2 -> render axes") {
    const float m[16] = {1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1};
    const float mn[3] = {-1, -2, -3}, mx[3] = {4, 5, 6};
    mc2shadow::Vec3 lo, hi;
    instanceBox(m, mn, mx, lo, hi);   // (x, y, z) -> (-x, z, y)
    CHECK(lo.x == doctest::Approx(-4)); CHECK(hi.x == doctest::Approx(1));
    CHECK(lo.y == doctest::Approx(-3)); CHECK(hi.y == doctest::Approx(6));
    CHECK(lo.z == doctest::Approx(-2)); CHECK(hi.z == doctest::Approx(5));
}

TEST_CASE("instance box: translation lands in each component") {
    const float m[16] = {1, 0, 0, 10,  0, 1, 0, 20,  0, 0, 1, 30,  0, 0, 0, 1};
    const float mn[3] = {0, 0, 0}, mx[3] = {1, 1, 1};
    mc2shadow::Vec3 lo, hi;
    instanceBox(m, mn, mx, lo, hi);
    CHECK(lo.x == doctest::Approx(-11)); CHECK(hi.x == doctest::Approx(-10));
    CHECK(lo.y == doctest::Approx(30));  CHECK(hi.y == doctest::Approx(31));
    CHECK(lo.z == doctest::Approx(20));  CHECK(hi.z == doctest::Approx(21));
}
