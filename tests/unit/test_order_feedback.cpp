#include "doctest.h"
#include "../../code/order_feedback.h"
#include "../../Gates/render_options.h"

// The single bar folds pilot wounds into the mech length (BattleMech::getTotalEffectiveness); the pips are the pilot alone:
// six, one per health point, green at 5-6, yellow at 3-4, red at 1-2.
TEST_CASE("order feedback/pilot pips: lit count and colour for 6, 5, 4, 3, 2, 1, 0 health") {
    using namespace mc2::feedback;
    struct Case { int health; int lit; std::uint32_t colour; };
    const Case cases[] = {
        {6, 6, kPipGreen}, {5, 5, kPipGreen}, {4, 4, kPipYellow}, {3, 3, kPipYellow},
        {2, 2, kPipRed}, {1, 1, kPipRed}, {0, 0, 0},
    };
    for (const auto& c : cases) {
        const float wounds = kPilotLethalWounds - static_cast<float>(c.health);
        CHECK(pilotPipsLit(wounds) == c.lit);
        CHECK(pilotPipColour(pilotPipsLit(wounds)) == c.colour);
    }
    CHECK(pilotPipsLit(kPilotLethalWounds) == 0);           // never negative
    CHECK(pilotPipsLit(kPilotLethalWounds + 3.0f) == 0);
    CHECK(pilotPipsLit(-2.0f) == kPilotPips);               // clamped: never more than six
    CHECK(pilotPipsLit(2.4f) == 4);                         // a half-lost point counts as lost
    CHECK(pilotPipsLit(2.5f) == 3);
    CHECK(pilotPipColour(-1) == 0);
    CHECK(pilotPipColour(9) == kPipGreen);
    CHECK((kPipGreen >> 8 & 0xff) > (kPipGreen >> 16 & 0xff) + 100);   // green, not lilac
}

// The walk arrow is the stock size at every Cursor size. The bar markers (run, jump) are stock size x the player's CursorSize
// scale, the scale the mouse cursor gets.
TEST_CASE("order feedback/bar markers are stock size times the cursor scale and stock at scale 1; the walk arrow never scales") {
    using mc2::feedback::waypointMarkerScale;
    for (const int cursorSize : {-1, 0, 1, 2, 3, 9})
        CHECK(waypointMarkerScale(false, cursorSize) == 1.0f);
    CHECK(waypointMarkerScale(true, 0) == 1.0f);
    CHECK(waypointMarkerScale(true, 3) == 3.0f);
    for (const int cursorSize : {0, 1, 2, 3})
        for (const float stock : {12.0f, 30.0f, 47.5f})
            CHECK(stock * waypointMarkerScale(true, cursorSize) == doctest::Approx(stock * mc2::cursorScaleFactor(cursorSize)));
    for (const float stock : {12.0f, 30.0f, 47.5f}) {
        CHECK(stock * waypointMarkerScale(true, 1) == doctest::Approx(stock * 1.5f));
        CHECK(stock * waypointMarkerScale(true, 2) == doctest::Approx(stock * 2.0f));
        CHECK(stock * waypointMarkerScale(true, 3) == doctest::Approx(stock * 3.0f));
    }
    CHECK(30.0f * waypointMarkerScale(true, 0) == 30.0f);   // scale 1 is the stock size exactly
    // The shipped default is stock, and a saved value out of range reads as 1x like the cursor does.
    const int shippedDefault = mc2::options::RenderOptions{}.cursorSize;
    CHECK(shippedDefault == 0);
    CHECK(waypointMarkerScale(true, shippedDefault) == 1.0f);
    CHECK(waypointMarkerScale(true, 9) == 1.0f);
    CHECK(waypointMarkerScale(true, -1) == 1.0f);
}
