// ACCESS-10 keyboard menus: focus order and moves over a defs-UI page's buttons (gui/menu_focus.h).
#include "doctest.h"
#include "../../gui/menu_focus.h"
#include "../../GuiRuntime/GraphicsPanelModel.h"
#include <cstring>

namespace mf = mc2::menufocus;
using K = mf::Key;

namespace {
// A 2x2 grid plus a disabled button and a slightly lower button on the top row (same row within half a height).
std::vector<mf::Item> grid() {
    return {
        {300, 100, 80, 20, true},   // 0 top right
        {100, 104, 80, 20, true},   // 1 top left (4 px lower: same row)
        {100, 200, 80, 20, true},   // 2 bottom left
        {300, 200, 80, 20, true},   // 3 bottom right
        {200, 150, 80, 20, false},  // 4 disabled, middle
    };
}
}  // namespace

TEST_CASE("menu focus/reading order: rows top to bottom, left to right, disabled skipped") {
    const auto order = mf::readingOrder(grid());
    REQUIRE(order.size() == 4);
    CHECK(order[0] == 1);
    CHECK(order[1] == 0);
    CHECK(order[2] == 2);
    CHECK(order[3] == 3);
    CHECK(mf::readingOrder({}).empty());
}

TEST_CASE("menu focus/Tab and Shift+Tab step and wrap; no focus starts at the first or last") {
    const auto g = grid();
    CHECK(mf::navigate(g, -1, K::Next) == 1);
    CHECK(mf::navigate(g, -1, K::Prev) == 3);
    CHECK(mf::navigate(g, 1, K::Next) == 0);
    CHECK(mf::navigate(g, 3, K::Next) == 1);   // wraps
    CHECK(mf::navigate(g, 1, K::Prev) == 3);   // wraps back
    CHECK(mf::navigate(g, 4, K::Next) == 1);   // a disabled focus restarts
    CHECK(mf::navigate(g, 2, K::None) == 2);
    CHECK(mf::navigate({}, -1, K::Next) == -1);
}

TEST_CASE("menu focus/arrows move to the nearest button that way, skip disabled ones, stay put at an edge") {
    const auto g = grid();
    CHECK(mf::navigate(g, 1, K::Right) == 0);
    CHECK(mf::navigate(g, 1, K::Down) == 2);
    CHECK(mf::navigate(g, 3, K::Up) == 0);
    CHECK(mf::navigate(g, 3, K::Left) == 2);
    CHECK(mf::navigate(g, 0, K::Up) == 0);       // nothing above
    CHECK(mf::navigate(g, 0, K::Right) == 0);    // nothing to the right
    CHECK(mf::navigate(g, -1, K::Down) == 1);    // no focus: first in reading order
}

TEST_CASE("menu focus/the Game Rules page keeps its own keys; the option ships off on the ACCESSIBILITY page") {
    CHECK(mf::pageHasOwnKeyboard("game.mcl_gamerules"));
    CHECK_FALSE(mf::pageHasOwnKeyboard("game.mcl_mainmenu"));
    CHECK_FALSE(mf::pageHasOwnKeyboard(nullptr));
    const mc2::options::RenderOptions d;
    CHECK_FALSE(d.keyboardMenus);
    const mc2::options::gfxpanel::Row* found = nullptr;
    for (const auto& row : mc2::options::gfxpanel::kRows) if (std::strcmp(row.key, "KeyboardMenus") == 0) found = &row;
    REQUIRE(found != nullptr);
    CHECK(found->section == mc2::options::gfxpanel::Section::AccessControls);
}

TEST_CASE("menu focus/Enter acts once across press, hold and release, and the dialog's native YES stands down") {
    // key status per frame: 0 free, 1 pressed, 2 held, 3 released; the dialog-transition frames are the same cycle seen by the dialog
    const int cycle[] = {0, 1, 2, 2, 3, 0, 0};
    const int dialogScreen = 0, *self = &dialogScreen;
    mf::setKeyboardFocusOwner(self, true);   // the page of this dialog holds a keyboard focus on button 7
    int focusedSent = 0, yesSent = 0, lastId = -1;
    for (const int key : cycle) {
        const int act = mf::activation(7, key == 3, false);
        if (act >= 0) { ++focusedSent; lastId = act; }
        if (key == 3 && !mf::ownsEnter(self)) ++yesSent;      // logisticsdialog.cpp: YES on KEY_RELEASED unless a focus owns Enter
    }
    CHECK(focusedSent == 1); CHECK(lastId == 7); CHECK(yesSent == 0);

    mf::setKeyboardFocusOwner(self, false);  // no focus (Tab never pressed): native Enter alone, exactly one YES
    focusedSent = yesSent = 0;
    for (const int key : cycle) {
        if (mf::activation(-1, key == 3, false) >= 0) ++focusedSent;
        if (key == 3 && !mf::ownsEnter(self)) ++yesSent;
    }
    CHECK(focusedSent == 0); CHECK(yesSent == 1);

    mf::setKeyboardFocusOwner(self, true);   // another dialog opened mid-cycle: its address never matches the old owner
    const int otherScreen = 0;
    CHECK_FALSE(mf::ownsEnter(&otherScreen));
    CHECK(mf::activation(7, false, false) == -1);   // press and hold never act
    mf::setKeyboardFocusOwner(self, false);
    CHECK_FALSE(mf::ownsEnter(self));
    CHECK(mf::activation(7, false, true) == 7);     // Space releases the same way
}

TEST_CASE("menu focus/one owner: a parent screen yields while its tab page is active, and takes the keys back after") {
    int parent = 0, tabPage = 0;
    mf::setYieldsToChild(&parent, true);
    CHECK(mf::yieldsToChild(&parent));
    CHECK_FALSE(mf::yieldsToChild(&tabPage));   // the tab page itself owns Tab/Enter
    // stock Audio tab: 11 buttons on the tab page vs 6 on the parent; 11 Tabs on the owner reach item 10 and Enter acts once, on it only
    std::vector<mf::Item> items;
    for (int i = 0; i < 11; ++i) items.push_back({10, 10 + i * 30, 80, 20, true});
    int focus = -1, actions = 0;
    for (int tab = 0; tab < 11; ++tab) focus = mf::navigate(items, focus, K::Next);
    CHECK(focus == 10);
    if (!mf::yieldsToChild(&tabPage)) actions += mf::activation(focus, true, false) >= 0;
    if (!mf::yieldsToChild(&parent)) actions += mf::activation(5, true, false) >= 0;   // the parent's focus would have wrapped to CANCEL
    CHECK(actions == 1);
    mf::setYieldsToChild(&parent, false);
    CHECK_FALSE(mf::yieldsToChild(&parent));
}

TEST_CASE("menu focus/keyboard activation hand-off reaches only the owning screen, once") {
    int missionPage = 0, other = 0;
    unsigned long id = 0;
    CHECK_FALSE(mf::takeActivated(&missionPage, id));
    mf::noteActivated(&missionPage, 4242);
    CHECK_FALSE(mf::takeActivated(&other, id));
    CHECK(mf::takeActivated(&missionPage, id));
    CHECK(id == 4242);
    CHECK_FALSE(mf::takeActivated(&missionPage, id));   // taken: a held key never repeats it
}
