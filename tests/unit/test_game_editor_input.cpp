#include "doctest.h"
#include "../../code/game_editor_input.h"

TEST_CASE("editor viewport wheel: idle frames never zoom, notches pick a direction") {
    CHECK(game_editor::zoomDirection(0.f) == 0);
    CHECK(game_editor::zoomDirection(1.f) == 1);
    CHECK(game_editor::zoomDirection(-2.f) == -1);
}
TEST_CASE("editor exit confirms only when there are edits") {
    CHECK_FALSE(game_editor::exitNeedsConfirm(false));
    CHECK(game_editor::exitNeedsConfirm(true));
}
