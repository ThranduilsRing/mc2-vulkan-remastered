#include "doctest.h"
#include "../../code/order_feedback.h"
#include "../../Gates/render_options.h"

// The single bar folds pilot wounds into the mech length (BattleMech::getTotalEffectiveness); this is the value of the
// separate pilot bar shown beside it.
TEST_CASE("order feedback/pilot bar runs full at no wounds and empty at the lethal count") {
    CHECK(mc2::feedback::pilotBar(0.0f) == 1.0f);
    CHECK(mc2::feedback::pilotBar(3.0f) == doctest::Approx(0.5f));
    CHECK(mc2::feedback::pilotBar(6.0f) == 0.0f);
    CHECK(mc2::feedback::pilotBar(-1.0f) == 1.0f);   // clamped: never longer than full
    CHECK(mc2::feedback::pilotBar(9.0f) == 0.0f);
}

// The marker is the stock spinner drawn at stock size x the player's CursorSize scale: the scale the mouse cursor gets.
TEST_CASE("order feedback/move marker is stock size times the cursor scale, and stock at scale 1") {
    using mc2::feedback::moveMarkerScale;
    CHECK(moveMarkerScale(0) == 1.0f);
    CHECK(moveMarkerScale(3) == 3.0f);
    for (const int cursorSize : {0, 1, 2, 3})
        for (const float stock : {12.0f, 30.0f, 47.5f})
            CHECK(stock * moveMarkerScale(cursorSize) == doctest::Approx(stock * mc2::cursorScaleFactor(cursorSize)));
    for (const float stock : {12.0f, 30.0f, 47.5f}) {
        CHECK(stock * moveMarkerScale(1) == doctest::Approx(stock * 1.5f));
        CHECK(stock * moveMarkerScale(2) == doctest::Approx(stock * 2.0f));
        CHECK(stock * moveMarkerScale(3) == doctest::Approx(stock * 3.0f));
    }
    CHECK(30.0f * moveMarkerScale(0) == 30.0f);   // scale 1 is the stock size exactly
    // The shipped default is stock, and a saved value out of range reads as 1x like the cursor does.
    const int shippedDefault = mc2::options::RenderOptions{}.cursorSize;
    CHECK(shippedDefault == 0);
    CHECK(moveMarkerScale(shippedDefault) == 1.0f);
    CHECK(moveMarkerScale(9) == 1.0f);
    CHECK(moveMarkerScale(-1) == 1.0f);
}
