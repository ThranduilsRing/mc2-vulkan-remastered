// Trigger: code/attack_goal_rules.h (attack goal choice: out-of-range penalty and range-delta repath).
#include "doctest.h"

#include "attack_goal_rules.h"

#include <cmath>

using namespace mc2::attack_goal;

TEST_CASE("attack goal: cells within the longest weapon carry no penalty, cells beyond grow with distance") {
    CHECK(outOfRangePenalty(0.0f, 18.7f) == 0);
    CHECK(outOfRangePenalty(18.7f, 18.7f) == 0);
    CHECK(outOfRangePenalty(19.0f, 18.7f) >= kOutOfRangeBase);
    long last = 0;
    for (float d = 19.0f; d < 44.0f; d += 1.0f) {
        const long p = outOfRangePenalty(d, 18.7f);
        CHECK(p > last);
        last = p;
    }
    // The window corner (30,30 cells, ~362 m) is penalized; the stock ring loop stopped at ring 29 and missed it.
    CHECK(outOfRangePenalty(std::sqrt(30.0f * 30.0f * 2.0f), 29.3f) > kOutOfRangeBase);
}

TEST_CASE("attack goal: a unit whose optimal ring is water still picks a cell its weapons reach") {
    // mc2_02 island UrbanMech: max range 160 m (18.7 cells), the unit starts 35 cells out, every cell nearer than 15 cells is water
    // (unreachable). Score each reachable cell the way calcMoveGoal does: range penalty plus one point per Manhattan cell of travel.
    const float maxRange = 18.7f;
    const int startR = 35, startC = 0;
    long bestWeight = -999999;
    float bestDist = 0.0f;
    for (int r = -30; r <= 30; ++r)
        for (int c = -30; c <= 30; ++c) {
            const float d = std::sqrt(static_cast<float>(r * r + c * c));
            if (d < 15.0f) continue;
            const long travel = std::labs(r - startR) + std::labs(c - startC);
            const long w = -outOfRangePenalty(d, maxRange) - travel;
            if (w > bestWeight) { bestWeight = w; bestDist = d; }
        }
    CHECK(bestDist <= maxRange);
}

TEST_CASE("attack goal: a unit already in weapon range keeps its cell on a too-far repath") {
    CHECK_FALSE(forceNewCell(40.0f, true));   // farther than optimal, weapons reach: hold and fire
    CHECK(forceNewCell(40.0f, false));        // out of range: move
    CHECK(forceNewCell(-40.0f, true));        // too close: back off
}

TEST_CASE("attack goal: a ring cell takes its row from the row origin and its column from the column origin") {
    const int goalCell[2] = {120, 340};
    const int mapCellUL[2] = {90, 300};   // row and column origin differ
    const GoalMapCell c = optimalRingCell(goalCell, mapCellUL, 3, -4);
    CHECK(c.row == 120 - 90 + 3);
    CHECK(c.col == 340 - 300 - 4);
}

TEST_CASE("combat maneuver holds a range band and adjusts to range advantage and heat") {
    CHECK(maneuverRange(106, 100, 30, 150, 160, 10, false) == 116);
    CHECK(maneuverRange(104, 100, 30, 150, 145, 10, false) == 104);
    CHECK(maneuverRange(80, 100, 30, 180, 125, 10, false) == 125);
    CHECK(maneuverRange(148, 100, 30, 150, 160, 10, true) == 150);
    CHECK(maneuverRange(155, 100, 30, 150, 145, 10, false) == 110);
}

TEST_CASE("combat maneuver prefers usable cover and opens a firing line after sheltering") {
    const auto exposed = maneuverScore(0, 0, 10, true, true, false, false, true);
    CHECK(maneuverScore(0, 0, 10, true, false, false, false, true) > exposed);
    CHECK(maneuverScore(0, 0, 10, false, false, true, false, true) > exposed);
    CHECK(maneuverScore(0, 0, 10, false, false, false, false, true) < exposed);
    CHECK(maneuverScore(0, 0, 10, true, true, false, false, false) >
          maneuverScore(0, 0, 10, false, false, true, false, false));
    CHECK(maneuverScore(0, 10, 10, true, true, false, false, true) > exposed);
}

TEST_CASE("combat maneuver hit and run breaks away within preferred range or under heat") {
    CHECK(hitAndRunRange(120, 100, 10, false) == 110);
    CHECK(hitAndRunRange(100, 100, 10, false) == 110);
    CHECK(hitAndRunRange(120, 100, 10, true) == 130);
}
