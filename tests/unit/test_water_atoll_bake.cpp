// The atoll sea on a map whose water lies at height 0 or below: the level is a height, not a switch. mc2_24 and mc2_06 have their water at 0,
// mc2_03 at -100. Before, a level of 0 or less read as "no atoll": no fields were baked and the shader drew the ordinary sea.
#include "doctest.h"
#include "../../GameOS/gameos/water_atoll_bake.h"

using namespace mc2::water;

TEST_CASE("AtollBake/level: every water level gets its atoll when the key is on") {
    for (const float level : {350.0f, 1.0f, 0.0f, -0.0f, -1.0f, -100.0f, -300.0f}) {
        CAPTURE(level);
        const AtollBake baked = atollBakeFor(1.0f, level);
        CHECK(baked.on); CHECK(baked.sea == level);
        CHECK(atollStrength(baked, 0.6f) == 0.6f);
        CHECK_FALSE(atollBakeFor(0.0f, level).on);                 // the key is off
        CHECK(atollStrength(atollBakeFor(0.0f, level), 0.6f) == 0.0f);   // the key was turned on after the bake: ordinary sea until the fields are there
    }
    CHECK_FALSE(atollBakeFor(1.0f, std::nullopt).on);              // mission load: the level is not known yet
}

TEST_CASE("AtollBake/cache: the fields are baked again when the atoll is switched on, off or its level moves, and only then") {
    const AtollBake none = atollBakeFor(1.0f, std::nullopt), off = atollBakeFor(0.0f, 350.0f), zero = atollBakeFor(1.0f, 0.0f);
    CHECK(none == off); CHECK(off == atollBakeFor(0.0f, -100.0f));   // off is off, whatever the level
    CHECK_FALSE(zero == none);                                       // the step from the load to the first water frame of a map at level 0
    CHECK_FALSE(zero == atollBakeFor(1.0f, -100.0f)); CHECK_FALSE(atollBakeFor(1.0f, -100.0f) == atollBakeFor(1.0f, 100.0f));
    CHECK(zero == atollBakeFor(0.4f, 0.0f));                         // a weaker swell reads the same fields
}
