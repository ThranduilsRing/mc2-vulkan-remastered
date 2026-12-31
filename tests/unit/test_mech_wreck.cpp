#include "doctest.h"
#include "mech_death_policy.h"
#include "mover_recovery_rules.h"
#include <initializer_list>
#include <limits>

TEST_CASE("mech wreck: recoverable table and refusal reasons") {
    CHECK(mc2wreck::recoverable(true, true, false, EJECTION_DEATH));
    CHECK_FALSE(mc2wreck::recoverable(true, true, true, CORE_EXPLOSION_DEATH));
    CHECK_FALSE(mc2wreck::recoverable(true, true, false, CORE_EXPLOSION_DEATH));
    CHECK_FALSE(mc2wreck::recoverable(true, true, false, SELF_DESTRUCT_DEATH));
    CHECK_FALSE(mc2wreck::recoverable(false, true, false, EJECTION_DEATH));
    CHECK(mc2wreck::recoverRefusal(true, true, true, ENGINE_DEATH) == mc2wreck::RecoverRefusal::Destroyed);
    CHECK(mc2wreck::recoverRefusal(true, false, false, -1) == mc2wreck::RecoverRefusal::NotDisabled);
    CHECK(mc2wreck::recoverRefusalText(mc2wreck::RecoverRefusal::Destroyed)[0] != '\0');
}

TEST_CASE("mech wreck: hover cursor, click and recovery-mover order agree over status x cause") {
    // The call sites all reduce to recoverRefusal()==None; this pins that against the stock click rule.
    for (bool mech : {false, true})
        for (bool disabled : {false, true})
            for (bool destroyed : {false, true})
                for (int cause = DEBUGGER_DEATH; cause <= SELF_DESTRUCT_DEATH; ++cause) {
                    const bool cursor = mc2wreck::recoverRefusal(mech, disabled, destroyed, cause) == mc2wreck::RecoverRefusal::None;
                    const bool click = mc2wreck::recoverable(mech, disabled, destroyed, cause);
                    const bool stock = mech && disabled && !destroyed && cause != CORE_EXPLOSION_DEATH && cause != SELF_DESTRUCT_DEATH;
                    CHECK(cursor == click);
                    CHECK(click == stock);
                }
}

TEST_CASE("mech wreck: bounded recovery terminates and tuning is clamped") {
    int calls = 0;
    CHECK(mc2wreck::recoverBounded([&] { return ++calls >= 12; }));
    CHECK(calls == 12);
    calls = 0;
    CHECK_FALSE(mc2wreck::recoverBounded([&] { ++calls; return false; }, 64));
    CHECK(calls == 64);
    CHECK(mc2wreck::recoverTuningValid(5.0f, 5.0f));
    CHECK_FALSE(mc2wreck::recoverTuningValid(0.0f, 5.0f));
    CHECK_FALSE(mc2wreck::recoverTuningValid(5.0f, 0.0f));
    CHECK_FALSE(mc2wreck::recoverTuningValid(5.0f, -1.0f));
    CHECK_FALSE(mc2wreck::recoverTuningValid(std::numeric_limits<float>::infinity(), 5.0f));
    CHECK_FALSE(mc2wreck::recoverTuningValid(std::numeric_limits<float>::quiet_NaN(), 5.0f));
}

TEST_CASE("mech wreck: salvage rejects reactor and self destruct even with salvage all") {
    for (bool all : {false, true}) {
        for (bool destroyed : {false, true}) {
            CHECK_FALSE(mc2wreck::salvageable(true, destroyed, CORE_EXPLOSION_DEATH, all));
            CHECK_FALSE(mc2wreck::salvageable(true, destroyed, SELF_DESTRUCT_DEATH, all));
        }
        for (int cause : {DEBUGGER_DEATH, ENGINE_DEATH, PILOT_DEATH, EJECTION_DEATH, UNDETERMINED_DEATH})
            CHECK(mc2wreck::salvageable(true, false, cause, all));
        CHECK_FALSE(mc2wreck::salvageable(false, false, -1, all));
    }
    CHECK_FALSE(mc2wreck::salvageable(true, true, ENGINE_DEATH));
}

TEST_CASE("mech wreck: retain fall animation unless a posed replacement hulk exists") {
    CHECK(mc2wreck::animate(false, false));
    CHECK(mc2wreck::animate(true, false));
    CHECK_FALSE(mc2wreck::animate(true, true));
}

TEST_CASE("mover recovery: weapons in still-destroyed arms stay down, surviving-location weapons recover") {
    const bool destroyed[] = {false, false, false, false, true, true, false, false}; // left and right arm lost
    auto gone = [&](int loc) { return destroyed[loc]; };
    const long numOther = 2, numWeapons = 3;
    CHECK_FALSE(mc2::mover_recovery::restoreOnRecover(2, numOther, numWeapons, 4, gone)); // left arm weapon
    CHECK_FALSE(mc2::mover_recovery::restoreOnRecover(3, numOther, numWeapons, 5, gone)); // right arm weapon
    CHECK(mc2::mover_recovery::restoreOnRecover(4, numOther, numWeapons, 1, gone));      // torso weapon
    CHECK(mc2::mover_recovery::restoreOnRecover(0, numOther, numWeapons, 4, gone));      // non-weapon item
}
