#include "doctest.h"
#include "../../code/weaponbolt_point.h"

// Trigger paths: code/weaponbolt_point.h, code/weaponbolt_update.cpp (impactPoint), code/weaponbolt.cpp (Load).
using namespace mc2::bolt_point;

TEST_CASE("weaponbolt point/no target and no point ends at the bolt's own position")
{
    const glm::vec3 own{3.0f, 4.0f, 5.0f};
    CHECK(storedOr(nullptr, own) == own);
}

TEST_CASE("weaponbolt point/target gone before the first update, sight shot without a point")
{
    const glm::vec3 own{1.0f, 2.0f, 3.0f}, last{9.0f, 8.0f, 7.0f};
    CHECK(storedOr(&last, own) == last);   // the last point survives a vanished target
    CHECK(storedOr(nullptr, own) == own);  // a sight shot that never got its point does not read address 0
}

TEST_CASE("weaponbolt point/saved and loaded bolt keeps a live sight point, drops only an all-equal non-sight point")
{
    CHECK(loadsAsAbsent(false, true, {0.0f, 0.0f, 0.0f}));
    CHECK(loadsAsAbsent(false, true, {5.0f, 5.0f, 5.0f}));
    CHECK_FALSE(loadsAsAbsent(false, true, {1.0f, 2.0f, 3.0f}));
    CHECK_FALSE(loadsAsAbsent(true, true, {0.0f, 0.0f, 0.0f}));   // live sight shot at the origin
    CHECK(loadsAsAbsent(true, false, {0.0f, 0.0f, 0.0f}));        // retired bolt
}

TEST_CASE("weaponbolt point/mech without an appearance is not read through it")
{
    CHECK(useHitNode(true, true));
    CHECK_FALSE(useHitNode(true, false));
    CHECK_FALSE(useHitNode(false, true));
}
