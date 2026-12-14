// Ember hunt-030 H05/H08, hunt-031 H08/H09: capacity guards for mission init and briefing arrays.
#include "doctest.h"
#include "../../code/mission_init_caps.h"

TEST_CASE("hasRoom: appends stop at the capacity, never past it") {
    CHECK(mc2::caps::hasRoom(0, 255));
    CHECK(mc2::caps::hasRoom(254, 255));
    CHECK_FALSE(mc2::caps::hasRoom(255, 255));
    CHECK_FALSE(mc2::caps::hasRoom(1000, 256));
    CHECK_FALSE(mc2::caps::hasRoom(-1, 50));
}

TEST_CASE("pixelsFit: a thumbnail header larger than its payload is rejected") {
    CHECK(mc2::caps::pixelsFit(64 * 64 * 4, 64, 64, 32));
    CHECK_FALSE(mc2::caps::pixelsFit(64 * 64 * 4 - 1, 64, 64, 32));
    CHECK_FALSE(mc2::caps::pixelsFit(100, 30000, 30000, 32));
    CHECK_FALSE(mc2::caps::pixelsFit(100, 0, 8, 32));
    CHECK_FALSE(mc2::caps::pixelsFit(100, 8, 8, 0));
}
