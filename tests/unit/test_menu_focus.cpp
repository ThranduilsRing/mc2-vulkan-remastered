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
    CHECK(mf::pageHasOwnKeyboard("game.mcl_campaign_options"));   // its own focus row: Enter must not also press the generic focus (Back)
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

TEST_CASE("menu focus/one owner: parent and tab page share one ring through route(), and Enter acts on one") {
    int parent = 0, tabPage = 0;
    mf::setGroup(&parent, &tabPage, true);
    CHECK(mf::inGroup(&parent));
    CHECK(mf::inGroup(&tabPage));
    // Options: 6 parent buttons (4 tab selectors, ACCEPT, CANCEL) in a row at the bottom, 3 buttons on the tab page above them
    std::vector<mf::Item> top, page;
    for (int i = 0; i < 6; ++i) top.push_back({10 + i * 90, 500, 80, 20, true});
    for (int i = 0; i < 3; ++i) page.push_back({10, 10 + i * 30, 80, 20, true});
    int pf = -1, cf = -1;
    const auto frame = [&](K key) {   // production order: the parent updates, then the tab page
        pf = mf::route(&parent, top, pf, key);
        cf = mf::route(&tabPage, page, cf, key);
        mf::setKeyboardFocusOwner(&parent, pf >= 0);
        mf::setKeyboardFocusOwner(&tabPage, cf >= 0);
        CHECK((pf >= 0) + (cf >= 0) <= 1);   // never two focused buttons
    };
    frame(K::None);
    CHECK((pf == -1 && cf == -1));
    for (int n = 0; n < 6; ++n) frame(K::Next);   // the parent ring: selectors, ACCEPT, CANCEL
    CHECK(pf == 5);
    frame(K::Next);                               // past CANCEL: the tab page, same frame
    CHECK((pf == -1 && cf == 0));
    frame(K::Next); frame(K::Next);
    CHECK(cf == 2);
    frame(K::Next);                               // past the last tab-page button: back to the parent, first button
    CHECK(mf::pendingEntry(&parent));
    CHECK_FALSE(mf::pendingEntry(&tabPage));
    frame(K::None);
    CHECK_FALSE(mf::pendingEntry(&parent));
    CHECK((pf == 0 && cf == -1));
    frame(K::Prev);                               // Shift+Tab from the first parent button: the tab page, last button
    CHECK((pf == -1 && cf == 2));
    // Enter reaches exactly the page that owns the focus
    int actions = 0;
    if (mf::ownsEnter(&tabPage)) actions += mf::activation(cf, true, false) >= 0;
    if (mf::ownsEnter(&parent)) actions += mf::activation(pf, true, false) >= 0;
    CHECK(actions == 1);
    // a tab selected by the parent's Enter: the new page keeps a stale focus of its own, which the group clears before it can act
    int otherPage = 0;
    mf::setGroup(&parent, &otherPage, true);
    CHECK_FALSE(mf::inGroup(&tabPage));
    CHECK(mf::route(&otherPage, page, 1, K::None) == -1);
    mf::setGroup(&parent, &tabPage, false);
    CHECK_FALSE(mf::inGroup(&otherPage));
    CHECK(mf::route(&tabPage, page, -1, K::Next) == 0);   // a lone page moves as before
}

TEST_CASE("menu focus/a focused list keeps Up/Down, a focused slider Left/Right; Tab and the other arrows still move the focus") {
    CHECK(mf::widgetKeepsKey(true, false, K::Up));
    CHECK(mf::widgetKeepsKey(true, false, K::Down));
    CHECK_FALSE(mf::widgetKeepsKey(true, false, K::Left));
    CHECK(mf::widgetKeepsKey(false, true, K::Right));
    CHECK_FALSE(mf::widgetKeepsKey(false, true, K::Down));
    CHECK_FALSE(mf::widgetKeepsKey(true, false, K::Next));
    CHECK_FALSE(mf::widgetKeepsKey(false, false, K::Up));   // a button has the arrows: they move the focus
    CHECK_FALSE(mf::widgetActs(2, 5));   // the press that moved the focus onto a slider/list leaves its value alone
    CHECK(mf::widgetActs(5, 5));
    CHECK_FALSE(mf::widgetActs(-1, -1));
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

TEST_CASE("menu focus/the focus ring is the one keyboard owner while a group is open") {
    int parent = 0, tabPage = 0;
    CHECK_FALSE(mf::takeKeyboardClaim());    // nothing claimed: ImGui keeps its navigation
    mf::setGroup(&parent, &tabPage, true);   // a group alone (mission selection) claims nothing
    CHECK_FALSE(mf::takeKeyboardClaim());
    mf::claimKeyboard();                     // Options updating: ImGui does not also act on Tab / Enter / Space
    CHECK(mf::takeKeyboardClaim());
    CHECK_FALSE(mf::takeKeyboardClaim());    // Options closed (no more claims): the next frame gives ImGui its keys back
    mf::setGroup(&parent, &tabPage, false);
}

TEST_CASE("menu focus/Tab leaves a capturing list, the arrows do not") {
    CHECK(mf::leavesList(K::Next));
    CHECK(mf::leavesList(K::Prev));
    CHECK_FALSE(mf::leavesList(K::Up));
    CHECK_FALSE(mf::leavesList(K::None));
}

TEST_CASE("menu focus/the layout switch is two stops of the one ring: a key cycle acts on one control") {
    int screen = 0;
    const auto g = grid();   // reading order 1, 0, 2, 3
    int focus = 3;           // the last button
    mf::setLayoutSwitch(&screen, true);
    mf::routeKeys(&screen, g, focus, K::Next, false);   // Tab past the last button: EXPERIMENTAL, no button focused
    CHECK((focus == -1 && mf::layoutSlot().focus == 0));
    mf::routeKeys(&screen, g, focus, K::Next, false);   // CLASSIC
    CHECK((focus == -1 && mf::layoutSlot().focus == 1));
    mf::routeKeys(&screen, g, focus, K::None, true);    // Enter released: the half, once, and no button acts
    CHECK(mf::activation(focus, true, false) == -1);
    CHECK(mf::takeLayoutActivation(&screen) == 1);
    CHECK(mf::takeLayoutActivation(&screen) == -1);
    mf::routeKeys(&screen, g, focus, K::Left, false);
    CHECK(mf::layoutSlot().focus == 0);
    mf::routeKeys(&screen, g, focus, K::Prev, false);   // Shift+Tab before EXPERIMENTAL: the last button, the switch lets go
    CHECK((focus == 3 && !mf::layoutHolds(&screen)));
    mf::routeKeys(&screen, g, focus, K::Next, false);   // one Tab moves one control, never two
    CHECK((focus == -1 && mf::layoutSlot().focus == 0));
    mf::setLayoutSwitch(&screen, false);                // a dialog opens: the switch lets go of the keys
    CHECK_FALSE(mf::layoutHolds(&screen));
    focus = 3;
    mf::routeKeys(&screen, g, focus, K::Next, false);   // no switch: the ring wraps as before
    CHECK(focus == 1);
}

TEST_CASE("menu focus/the pause menu owns the navigation keys only while it is up with the option on") {
    CHECK(mf::menuOwnsKey(true, true, true));
    CHECK_FALSE(mf::menuOwnsKey(false, true, true));   // option off: the mission keeps every key
    CHECK_FALSE(mf::menuOwnsKey(true, false, true));   // no pause menu: the camera keys scroll
    CHECK_FALSE(mf::menuOwnsKey(true, true, false));   // a letter hotkey is not the menu's
}

TEST_CASE("menu focus/a key the pause menu took stays the menu's until it comes up") {
    constexpr int kKey = 7;
    CHECK(mf::keyStaysOwned(kKey, true, true));         // pressed while the menu is up
    CHECK(mf::keyStaysOwned(kKey, false, true));        // the menu closed, the key is still held: no camera scroll
    CHECK_FALSE(mf::keyStaysOwned(kKey, false, false)); // released
    CHECK_FALSE(mf::keyStaysOwned(kKey, false, true));  // the next press belongs to the mission
    // The menu's own update runs first and Enter resumes: the menu claims the Tab held in that frame, then the mission's row sees the menu closed.
    CHECK(mf::keyStaysOwned(kKey, true, true));
    CHECK(mf::keyStaysOwned(kKey, false, true));
    CHECK_FALSE(mf::keyStaysOwned(kKey, false, false));
}
