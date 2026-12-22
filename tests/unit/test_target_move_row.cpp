#include "doctest.h"
#include "target_move_row.h"

TEST_CASE("targetMoveModifierRow clamps past the last row") {
    const long stock[5][2] = {{1, 0}, {2, 1}, {3, 2}, {4, 3}, {999, 4}};
    CHECK(targetMoveModifierRow(stock, 0.5f) == 0);
    CHECK(targetMoveModifierRow(stock, 3.5f) == 3);
    CHECK(targetMoveModifierRow(stock, 998.0f) == 4);
    const long noCatchAll[5][2] = {{1, 0}, {2, 1}, {3, 2}, {4, 3}, {5, 4}};
    CHECK(targetMoveModifierRow(noCatchAll, 6.0f) == 4);
}
