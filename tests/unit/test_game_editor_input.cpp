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

TEST_CASE("editor open: a pending journal blocks the map unless both files come from a layer above it") {
    using game_editor::MapSource;
    using game_editor::PendingLayer;
    const std::vector<game_editor::PendingMap> install{{"ridge", PendingLayer::Install}}, mod{{"ridge", PendingLayer::Mod}}, other{{"valley", PendingLayer::Install}};
    struct Row { const std::vector<game_editor::PendingMap>& pending; MapSource fit, pak; bool blocked; };
    const Row rows[] = {
        {install, MapSource::Mod, MapSource::Mod, false},          // loose or packed mod pair above the install journal
        {install, MapSource::Mod, MapSource::Install, true},       // only the mod FIT
        {install, MapSource::Install, MapSource::Install, true},   // no mod
        {install, MapSource::Stock, MapSource::Stock, true},       // a stock pack below does not rescue it
        {install, MapSource::Missing, MapSource::Mod, true},       // a missing file counts as blocked
        {mod, MapSource::Mod, MapSource::Mod, true},               // nothing is above the mod
        {other, MapSource::Install, MapSource::Install, false},    // an unrelated pending map
    };
    for (const auto& row : rows) CHECK(game_editor::mapBlocked(row.pending, "Ridge", row.fit, row.pak) == row.blocked);
}
