// ACCESS-11 screen reader prototype: what is said for the focused menu item, and when (gui/screen_reader.h).
#include "doctest.h"
#include "../../gui/screen_reader.h"
#include "../../GuiRuntime/GraphicsPanelModel.h"
#include <cstring>
#include <string>

namespace sr = mc2::screenreader;

TEST_CASE("screen reader: a button's label is its text, else the last part of its key") {
    CHECK(sr::labelFor("  SINGLE PLAYER ", "game.mcl_mainmenu.Button0") == "SINGLE PLAYER");
    CHECK(sr::labelFor("", "game.mcl_mainmenu.Button_Options") == "Button Options");
    CHECK(sr::labelFor(" \t", "plain") == "plain");
    CHECK(sr::labelFor("", "").empty());
}

TEST_CASE("screen reader: the newest line wins and at most one line is spoken per gap") {
    sr::AnnounceQueue q;
    std::string line;
    CHECK_FALSE(q.pop(0, line));                      // nothing pending
    q.push("A", 1000);
    q.push("B", 1010);                                // focus moved on before A was spoken: A is dropped
    REQUIRE(q.pop(1010, line));
    CHECK(line == "B");
    q.push("C", 1020);
    CHECK_FALSE(q.pop(1020, line));                   // inside the minimum gap after B
    REQUIRE(q.pop(1010 + sr::kMinGapMs, line));
    CHECK(line == "C");
    CHECK_FALSE(q.pop(5000, line));                   // spoken lines are not repeated
}

TEST_CASE("screen reader: the same line again soon is dropped, later it is spoken again") {
    sr::AnnounceQueue q;
    std::string line;
    q.push("OPTIONS", 0);
    REQUIRE(q.pop(0, line));
    q.push("OPTIONS", 500);                           // e.g. focus left and came back within the repeat window
    CHECK_FALSE(q.pop(800, line));
    q.push("OPTIONS", sr::kRepeatMs + 10);
    REQUIRE(q.pop(sr::kRepeatMs + 10, line));
    CHECK(line == "OPTIONS");
    q.push("", sr::kRepeatMs * 4);                    // empty text is never queued
    CHECK_FALSE(q.pop(sr::kRepeatMs * 4, line));
}

TEST_CASE("screen reader: A spoken, B queued, A queued again inside the repeat window says nothing") {
    sr::AnnounceQueue q;
    std::string line;
    q.push("A", 1000);
    REQUIRE(q.pop(1000, line));
    CHECK(line == "A");
    q.push("B", 1010);
    q.push("A", 1020);                                // focus returned to A: B is stale, A was just said
    CHECK_FALSE(q.pop(1150, line));
    CHECK_FALSE(q.pop(1200, line));
    q.push("B", 1300);                                // a genuinely new line still gets through
    REQUIRE(q.pop(1300, line));
    CHECK(line == "B");
}

TEST_CASE("screen reader: disabling with a pending line drops it and re-enabling starts clean") {
    sr::AnnounceQueue q;
    std::string line;
    q.push("A", 1000);
    REQUIRE(q.pop(1000, line));
    q.push("B", 1010);                                // pending when the option goes off
    q.clear();
    CHECK_FALSE(q.pop(5000, line));                   // no stale B after re-enabling
    q.push("A", 1100);                                // history forgotten too: A is announced again
    REQUIRE(q.pop(1100, line));
    CHECK(line == "A");
}

TEST_CASE("screen reader: the prototype row is on the accessibility page and off by default") {
    namespace gp = mc2::options::gfxpanel;
    const gp::Row* row = nullptr;
    for (const gp::Row& r : gp::kRows)
        if (std::strcmp(r.key, "ScreenReader") == 0) row = &r;
    REQUIRE(row != nullptr);
    CHECK(row->section == gp::Section::AccessControls);
    CHECK(row->rb == &mc2::options::RenderOptions::screenReader);
    CHECK_FALSE(mc2::options::RenderOptions{}.screenReader);
}
