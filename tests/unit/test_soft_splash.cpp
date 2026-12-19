#include "doctest.h"
#include "../../code/soft_splash.h"
#include <vector>

// Trigger paths: code/soft_splash.h, code/weaponbolt*.cpp.
TEST_CASE("soft splash/eligibility falloff and deterministic candidates")
{
    using namespace soft_splash;
    CHECK(eligible(true, false, 0, 0));
    CHECK_FALSE(eligible(false, false, 0, 0)); // Energy and ballistic.
    CHECK_FALSE(eligible(true, true, 0, 0));
    CHECK_FALSE(eligible(true, false, 3, 120));
    CHECK(damage(4, 0, 0.5f, true) == 2);
    CHECK(damage(4, 32 * 32, 0.5f, true) == 1);
    CHECK(damage(4, 64 * 64, 0.5f, true) == 0);
    CHECK(damage(4, 65 * 65, 0.5f, true) == 0);
    CHECK(damage(4, 56 * 56, 0.5f, true) == 0.25f);
    CHECK(damage(4, 57 * 57, 0.5f, true) == 0);
    CHECK_FALSE(candidate(true, false, false));
    CHECK_FALSE(candidate(false, true, false));
    CHECK_FALSE(candidate(false, false, true));
    CHECK(candidate(false, false, false));
    std::vector<int> selected;
    for (int i = 0; i < 5; ++i)
        if (candidate(false, i == 1, i == 3)) selected.push_back(i);
    CHECK(selected == std::vector<int>{0, 2, 4});
}

TEST_CASE("soft splash/infantry vehicles and mechs all take mild splash; single player has no floor")
{
    using namespace soft_splash;
    CHECK(factor(true, false) == 0.5f);    // infantry
    CHECK(factor(false, false) == 0.25f);  // vehicle
    CHECK(factor(false, true) == 0.15f);   // mech
    // A stock LRM5 missile (3.0 / 5 = 0.6) 10 units away: the old 0.25 floor zeroed it for everything past ~10.7 units.
    const float perMissile = 0.6f;
    CHECK(damage(perMissile, 30 * 30, factor(true, false), true) == 0.0f);   // multiplayer keeps the quantised floor
    CHECK(damage(perMissile, 30 * 30, factor(true, false), false) > 0.0f);   // single player applies it
    CHECK(damage(perMissile, 30 * 30, factor(false, true), false) > 0.0f);   // mechs too
    CHECK(damage(perMissile, 30 * 30, factor(true, false), false) > damage(perMissile, 30 * 30, factor(false, true), false));
}
