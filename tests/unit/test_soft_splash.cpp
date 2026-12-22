#include "doctest.h"
#include "../../code/soft_splash.h"
#include <vector>
#include <fstream>
#include <sstream>
#include <string>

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

// MISSILE-1221 item 3: shot.hitLocation indexes the armor table, so a blast from behind must take the rear-center armor.
TEST_CASE("soft splash/blast from behind lowers rear center armor by its full damage and leaves front armor alone")
{
    using namespace soft_splash;
    enum { kHead, kCt, kLt, kRt, kLarm, kRarm, kLleg, kRleg, kRct, kRlt, kRrt, kSlots };   // mech.h MECH_ARMOR_LOCATION_* order
    float armor[kSlots];
    for (float& a : armor) a = 50.0f;
    const float dealt = damage(4.0f, 10.0f * 10.0f, factor(false, true), false);
    REQUIRE(dealt > 0.0f);
    for (float angle : {135.0f, 170.0f, 180.0f, -135.0f, -180.0f})
        armor[mechArmorSlot(angle, kCt, kLt, kRt, kRct)] -= dealt;
    CHECK(armor[kRct] == doctest::Approx(50.0f - 5.0f * dealt));
    CHECK(armor[kCt] == 50.0f);
    CHECK(mechArmorSlot(0.0f, kCt, kLt, kRt, kRct) == kCt);
    CHECK(mechArmorSlot(45.0f, kCt, kLt, kRt, kRct) == kCt);
    CHECK(mechArmorSlot(90.0f, kCt, kLt, kRt, kRct) == kRt);
    CHECK(mechArmorSlot(-90.0f, kCt, kLt, kRt, kRct) == kLt);
}

TEST_CASE("soft splash/applySoftSplash picks the armor slot through mechArmorSlot with armor indices")
{
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/code/weaponbolt.cpp", std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    const std::string src = text.str();
    CHECK(src.find("soft_splash::mechArmorSlot(shot.entryAngle, MECH_ARMOR_LOCATION_CTORSO") != std::string::npos);
    CHECK(src.find("MECH_ARMOR_LOCATION_RCTORSO") != std::string::npos);
}
