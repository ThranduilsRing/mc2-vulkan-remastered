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

TEST_CASE("a destroyed part takes the same branch on both PCs of a match")
{
    CHECK(destroyedPartShutsDown(false, 3, 3));
    CHECK_FALSE(destroyedPartShutsDown(false, 3, 4));
    CHECK(destroyedPartShutsDown(true, 3, 3) == destroyedPartShutsDown(true, 3, 4));   // part of A, home A on one PC and B on the other
}

TEST_CASE("a placed object outside the map goes to the edge block, one inside keeps its block")
{
    // Side 130: 6 blocks a side, the last 10 columns and rows are the strip past the last whole block.
    CHECK(objectBlock(-1, -1, 130, 6).block == 0);
    CHECK_FALSE(objectBlock(-1, -1, 130, 6).inside);
    CHECK(objectBlock(129, 129, 130, 6).block == 35);   // was 6 * 6 + 6 = 42, past the table of 36
    CHECK(objectBlock(129, 129, 130, 6).vertex == 399);
    CHECK(objectBlock(130, 5, 130, 6).block == 30);
    CHECK_FALSE(objectBlock(130, 5, 130, 6).inside);
    CHECK(objectBlock(45, 67, 120, 6).block == 2 * 6 + 3);   // inside: the old sum
    CHECK(objectBlock(45, 67, 120, 6).vertex == 5 * 20 + 7);
    CHECK(objectBlock(45, 67, 120, 6).inside);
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
