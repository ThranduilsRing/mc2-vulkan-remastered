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

TEST_CASE("editor exit confirmation resumes the requested action") {
    game_editor::ExitConfirmation confirmation;
    CHECK(confirmation.accept()); // Exit Editor returns to logistics.
    CHECK(confirmation.takeClose().empty());
    confirmation.requestClose("ralt_escape");
    CHECK(confirmation.takeClose().empty());
    confirmation.cancel();
    CHECK(confirmation.takeClose().empty());
    for (auto reason : {"sdl_quit", "ralt_escape"}) {
        confirmation.requestClose(reason);
        CHECK_FALSE(confirmation.accept());
        CHECK(confirmation.takeClose() == reason);
        CHECK(confirmation.takeClose().empty());
    }
}
