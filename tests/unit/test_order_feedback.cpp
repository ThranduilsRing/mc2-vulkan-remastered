#include "doctest.h"
#include "../../code/order_feedback.h"

// The single bar folds pilot wounds into the mech length (BattleMech::getTotalEffectiveness); this is the value of the
// separate pilot bar shown beside it.
TEST_CASE("order feedback/pilot bar runs full at no wounds and empty at the lethal count") {
    CHECK(mc2::feedback::pilotBar(0.0f) == 1.0f);
    CHECK(mc2::feedback::pilotBar(3.0f) == doctest::Approx(0.5f));
    CHECK(mc2::feedback::pilotBar(6.0f) == 0.0f);
    CHECK(mc2::feedback::pilotBar(-1.0f) == 1.0f);   // clamped: never longer than full
    CHECK(mc2::feedback::pilotBar(9.0f) == 0.0f);
}

TEST_CASE("order feedback/marker outlasts the stock 2 s, then fades where the ordered units arrive") {
    using namespace mc2::feedback;
    CHECK(kMoveMarkerMaxHold > 2.0f);
    CHECK(moveMarkerFadeStart(2.0f, true, -1.0f) == -1.0f);
    CHECK(moveMarkerAlpha(2.0f, -1.0f) == 1.0f);
    // Units arrive at 2 s: the fade starts there and takes kMoveMarkerFade, not one frame.
    const float fadeAt = moveMarkerFadeStart(2.0f, false, -1.0f);
    CHECK(fadeAt == 2.0f);
    CHECK(moveMarkerAlpha(2.0f, fadeAt) == 1.0f);
    CHECK(moveMarkerAlpha(2.0f + kMoveMarkerFade * 0.5f, fadeAt) == doctest::Approx(0.5f));
    CHECK(moveMarkerAlpha(2.0f + kMoveMarkerFade, fadeAt) == doctest::Approx(0.0f));
    // Latched: a unit that resumes moving does not bring a fading marker back.
    CHECK(moveMarkerFadeStart(2.5f, true, fadeAt) == fadeAt);
    CHECK(moveMarkerAlpha(2.5f, fadeAt) < 1.0f);
}

TEST_CASE("order feedback/marker ends at the cap however long the move, and waits a minimum however short") {
    using namespace mc2::feedback;
    CHECK(moveMarkerFadeStart(kMoveMarkerMaxHold - 0.5f, true, -1.0f) == -1.0f);
    const float cap = moveMarkerFadeStart(kMoveMarkerMaxHold, true, -1.0f);
    CHECK(cap == kMoveMarkerMaxHold);
    CHECK(moveMarkerAlpha(kMoveMarkerMaxHold + kMoveMarkerFade, cap) == doctest::Approx(0.0f));
    CHECK(moveMarkerFadeStart(kMoveMarkerMinHold - 0.25f, false, -1.0f) == -1.0f);   // stopped at once: still shown a moment
    CHECK(moveMarkerFadeStart(kMoveMarkerMinHold, false, -1.0f) == kMoveMarkerMinHold);
    CHECK(kMoveMarkerMinHold >= 2.0f);   // a short move keeps it at least as long as the stock spinner
    CHECK(moveMarkerAlpha(-1.0f, -1.0f) == 0.0f);   // no order at all
}
