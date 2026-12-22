#include "doctest.h"
#include "mission_input_guard.h"

#include <cmath>
#include <limits>

using namespace mc2::mission_input;

TEST_CASE("pilot handle from a FIT part must be 0 or a populated in-range warrior slot")
{
    CHECK(pilotHandleUsable(0, 1025, false));
    CHECK(pilotHandleUsable(7, 1025, true));
    CHECK_FALSE(pilotHandleUsable(7, 1025, false));
    CHECK_FALSE(pilotHandleUsable(2000, 1025, true));
    CHECK_FALSE(pilotHandleUsable(1025, 1025, true));
    CHECK_FALSE(pilotHandleUsable(-3, 1025, true));
}

TEST_CASE("fixture amounts and team ids reject NaN, inf and out-of-range input")
{
    CHECK(fixtureAmountOk(12.0f, 1000.0f));
    CHECK_FALSE(fixtureAmountOk(std::numeric_limits<float>::quiet_NaN(), 1000.0f));
    CHECK_FALSE(fixtureAmountOk(std::numeric_limits<float>::infinity(), 1000.0f));
    CHECK_FALSE(fixtureAmountOk(1e9f, 1000.0f));
    CHECK(fixtureTeamOk(-1, 8));
    CHECK(fixtureTeamOk(7, 8));
    CHECK_FALSE(fixtureTeamOk(8, 8));
    CHECK_FALSE(fixtureTeamOk(-2, 8));
}
