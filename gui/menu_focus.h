// gui/menu_focus.h -- ACCESS-10 keyboard-only menu navigation: which button the keyboard focus moves to.
//
// WHAT: reading order (rows top to bottom, left to right within a row), Tab / Shift+Tab stepping with wrap, and arrow-key moves to the
// nearest button in that direction, over the enabled buttons of a defs-UI page (gui/UiDefs.cpp GameOSPage::update). WHY: the front end
// (main menu, logistics, options) is mouse-only; players who cannot use a mouse need Tab/arrows + Enter. Pure and header-only (standard
// library only) so the unit test drives the same rules the page uses. The option (KeyboardMenus) defaults off: no focus, no key reads.
#pragma once
#include <algorithm>
#include <cstdlib>
#include <vector>

namespace mc2::menufocus {

struct Item {
    int x = 0, y = 0, w = 0, h = 0;
    bool enabled = true;
};

enum class Key { None, Next, Prev, Up, Down, Left, Right };

inline int centreX(const Item& i) { return i.x + i.w / 2; }
inline int centreY(const Item& i) { return i.y + i.h / 2; }

// Enabled items in reading order: sorted by vertical centre, grouped into rows (an item whose centre lies within half the row's first item
// height of it joins that row), each row left to right.
inline std::vector<int> readingOrder(const std::vector<Item>& items) {
    std::vector<int> idx;
    for (int i = 0; i < static_cast<int>(items.size()); ++i)
        if (items[i].enabled && items[i].w > 0 && items[i].h > 0) idx.push_back(i);
    std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) { return centreY(items[a]) < centreY(items[b]); });
    std::vector<int> out;
    out.reserve(idx.size());
    for (std::size_t start = 0; start < idx.size();) {
        const int rowY = centreY(items[idx[start]]);
        const int tol = std::max(1, items[idx[start]].h / 2);
        std::size_t end = start + 1;
        while (end < idx.size() && centreY(items[idx[end]]) - rowY <= tol) ++end;
        std::vector<int> row(idx.begin() + static_cast<std::ptrdiff_t>(start), idx.begin() + static_cast<std::ptrdiff_t>(end));
        std::stable_sort(row.begin(), row.end(), [&](int a, int b) { return items[a].x < items[b].x; });
        out.insert(out.end(), row.begin(), row.end());
        start = end;
    }
    return out;
}

// Tab (dir +1) / Shift+Tab (dir -1): the next item in reading order, wrapping. No focus (or a focus no longer enabled) -> first / last.
inline int step(const std::vector<Item>& items, int current, int dir) {
    const std::vector<int> order = readingOrder(items);
    if (order.empty()) return -1;
    const auto it = std::find(order.begin(), order.end(), current);
    if (it == order.end()) return dir >= 0 ? order.front() : order.back();
    const int n = static_cast<int>(order.size());
    const int pos = static_cast<int>(it - order.begin());
    return order[((pos + (dir >= 0 ? 1 : -1)) % n + n) % n];
}

// Arrow keys: the enabled item whose centre lies in that direction, nearest by (distance along the arrow + 2 x sideways offset). None in
// that direction keeps the focus. No focus -> the first item in reading order.
inline int spatial(const std::vector<Item>& items, int current, int dx, int dy) {
    if (current < 0 || current >= static_cast<int>(items.size()) || !items[current].enabled) return step(items, -1, 1);
    const int cx = centreX(items[current]), cy = centreY(items[current]);
    int best = current;
    long bestScore = 0;
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        if (i == current || !items[i].enabled || items[i].w <= 0 || items[i].h <= 0) continue;
        const long ox = centreX(items[i]) - cx, oy = centreY(items[i]) - cy;
        const long along = ox * dx + oy * dy;
        if (along <= 0) continue;
        const long side = std::labs(ox * dy - oy * dx);
        const long score = along + 2 * side;
        if (best == current || score < bestScore) { best = i; bestScore = score; }
    }
    return best;
}

inline int navigate(const std::vector<Item>& items, int current, Key key) {
    switch (key) {
    case Key::Next:  return step(items, current, 1);
    case Key::Prev:  return step(items, current, -1);
    case Key::Up:    return spatial(items, current, 0, -1);
    case Key::Down:  return spatial(items, current, 0, 1);
    case Key::Left:  return spatial(items, current, -1, 0);
    case Key::Right: return spatial(items, current, 1, 0);
    default:         return current;
    }
}

// A focused list keeps Up/Down for its rows and a focused slider Left/Right for its value; the other arrows (and Tab) still move the focus.
inline bool widgetKeepsKey(bool onList, bool onSlider, Key key) {
    return (onList && (key == Key::Up || key == Key::Down)) || (onSlider && (key == Key::Left || key == Key::Right));
}

// Tab / Shift+Tab move the focus out of a list: a list that captures the next key (the hotkey list) takes it as navigation, never as a binding,
// and drops its pending selection.
inline bool leavesList(Key key) { return key == Key::Next || key == Key::Prev; }

// One key press acts once: the press that moved the focus onto a list or slider does not also move that widget.
inline bool widgetActs(int focusBefore, int focusAfter) { return focusAfter >= 0 && focusBefore == focusAfter; }

// ENTER/SPACE OWNERSHIP (review 12-19): one key cycle (press, hold, release) may act once. The focused button acts on RELEASE, the same
// edge the native dialogs use (code/logisticsdialog.cpp), and the screen holding a keyboard focus owns Enter: its native YES handler stands
// down for the whole cycle, so a press/release can never send both the focused button's message and YES.
inline int activation(int focus, bool returnReleased, bool spaceReleased) {
    return focus >= 0 && (returnReleased || spaceReleased) ? focus : -1;
}
inline const void*& enterOwnerSlot() {
    static const void* owner = nullptr;
    return owner;
}
inline void setKeyboardFocusOwner(const void* screen, bool hasFocus) {
    if (hasFocus) enterOwnerSlot() = screen;
    else if (enterOwnerSlot() == screen) enterOwnerSlot() = nullptr;
}
inline bool ownsEnter(const void* screen) { return screen && enterOwnerSlot() == screen; }

// ONE FOCUS OWNER (review 12-20, 12-25): a screen that composes a tab page (Options) updates parent and tab page in the same frame. One of
// the two holds the keyboard focus; the other has none. Tab past the last button of the holder (Shift+Tab past the first) hands the focus to
// the other page, so the tab selectors and ACCEPT/CANCEL of the parent and the buttons of the tab page are one ring, and Enter acts on one.
struct Group {
    const void* parent = nullptr;
    const void* child = nullptr;
    const void* holder = nullptr;
    int entering = 0;   // +1/-1: the holder was just handed the focus by Tab / Shift+Tab and takes its first / last button
};
inline Group& groupSlot() {
    static Group g;
    return g;
}
inline void setGroup(const void* parent, const void* child, bool childActive) {
    Group& g = groupSlot();
    if (childActive && (g.parent != parent || g.child != child)) g = {parent, child, parent, 0};
    else if (!childActive && g.parent == parent) g = {};
}
inline bool inGroup(const void* screen) { return screen && (groupSlot().parent == screen || groupSlot().child == screen); }
inline bool pendingEntry(const void* screen) {
    return screen && groupSlot().holder == screen && groupSlot().entering != 0;
}

// ONE KEYBOARD OWNER (review 12-28): while a screen runs a focus group (Options) the focus ring above is the only owner of Tab, the
// arrows, Enter and Space for the whole key cycle. ImGui's own keyboard navigation stands down (text entry aside), so one Space cannot
// press an ImGui swatch on its press and a legacy button on its release.
// The Options screen claims the keyboard on every frame it updates; the GUI layer takes the claim once per frame, so a claim never outlives the
// screen (cancel, accept, a crash-free teardown) by more than a frame and no other group (mission selection) holds it.
inline bool& keyboardClaimSlot() {
    static bool claimed = false;
    return claimed;
}
inline void claimKeyboard() { keyboardClaimSlot() = true; }
inline bool takeKeyboardClaim() {
    const bool claimed = keyboardClaimSlot();
    keyboardClaimSlot() = false;
    return claimed;
}

inline bool wrapsPast(const std::vector<Item>& items, int current, int dir) {
    const std::vector<int> order = readingOrder(items);
    if (order.empty()) return true;
    const auto it = std::find(order.begin(), order.end(), current);
    return it != order.end() && (dir >= 0 ? it + 1 == order.end() : it == order.begin());
}

// The focus of `self` after `key`: navigate() for a lone page; inside a group only the holder moves, and Tab past its end (or an empty
// page) passes the focus on. A page handed the focus takes its first / last button before it reads the key, so one Tab moves once.
inline int route(const void* self, const std::vector<Item>& items, int focus, Key key) {
    Group& g = groupSlot();
    if (!inGroup(self)) return navigate(items, focus, key);
    if (g.holder != self) return -1;
    const auto handOff = [&](int dir) {
        g.holder = g.holder == g.parent ? g.child : g.parent;
        g.entering = dir;
        return -1;
    };
    if (g.entering != 0) {
        const int dir = g.entering;
        g.entering = 0;
        const int first = step(items, -1, dir);
        return first >= 0 ? first : handOff(dir);
    }
    if (key == Key::Next || key == Key::Prev) {
        const int dir = key == Key::Next ? 1 : -1;
        if (focus >= 0 || readingOrder(items).empty())
            if (wrapsPast(items, focus, dir)) return handOff(dir);
    }
    return navigate(items, focus, key);
}

// ONE FOCUS RING FOR THE LAYOUT SWITCH (review 12-30): the EXPERIMENTAL / CLASSIC halves of Mech Lab and Mech Bay are two more stops after
// the page's last button in the same Tab cycle (Tab past the last button -> EXPERIMENTAL -> CLASSIC -> the first button; Shift+Tab backwards).
// While a half holds the focus the page's buttons hold none and do not act, so one key cycle acts on one control. Left/Right pick a half;
// Enter or Space on release returns it once, to the screen that registered the switch.
struct LayoutSwitch {
    const void* screen = nullptr;
    int focus = -1;       // 0 EXPERIMENTAL, 1 CLASSIC, -1 none
    int activated = -1;   // half pressed this frame
};
inline LayoutSwitch& layoutSlot() {
    static LayoutSwitch s;
    return s;
}
inline void setLayoutSwitch(const void* screen, bool allowed) {
    LayoutSwitch& s = layoutSlot();
    if (allowed) {
        if (s.screen != screen) s = {screen, -1, -1};
    } else if (s.screen == screen) {
        s = {};
    }
}
inline bool layoutHolds(const void* screen) { return screen && layoutSlot().screen == screen && layoutSlot().focus >= 0; }
inline bool hasLayoutSwitch(const void* screen) { return screen && layoutSlot().screen == screen; }
inline void dropLayoutFocus(const void* screen) {
    if (hasLayoutSwitch(screen)) layoutSlot().focus = -1;
}
inline int takeLayoutActivation(const void* screen) {
    LayoutSwitch& s = layoutSlot();
    if (!hasLayoutSwitch(screen)) return -1;
    const int half = s.activated;
    s.activated = -1;
    return half;
}
// One frame of the switch inside the page's ring. `ringFocus` is the page's own focus (item index, -1 none), changed in place.
inline void routeLayout(const void* screen, const std::vector<Item>& items, int& ringFocus, Key key, bool released) {
    LayoutSwitch& s = layoutSlot();
    if (!hasLayoutSwitch(screen)) return;
    if (s.focus >= 0) {
        ringFocus = -1;
        if (key == Key::Next || key == Key::Prev) {
            const int dir = key == Key::Next ? 1 : -1;
            const int half = s.focus + dir;
            if (half >= 0 && half <= 1) s.focus = half;
            else { s.focus = -1; ringFocus = step(items, -1, dir); }
        } else if (key == Key::Left) s.focus = 0;
        else if (key == Key::Right) s.focus = 1;
        else if (released) s.activated = s.focus;
    } else if ((key == Key::Next || key == Key::Prev) && wrapsPast(items, ringFocus, key == Key::Next ? 1 : -1)) {
        s.focus = key == Key::Next ? 0 : 1;
        ringFocus = -1;
    }
}

// One frame of keys for a page: the layout switch first (it may take or give back the focus), the page's own route() when it did neither.
inline void routeKeys(const void* screen, const std::vector<Item>& items, int& focus, Key key, bool released) {
    const bool wasHeld = layoutHolds(screen);
    routeLayout(screen, items, focus, key, released);
    if (!wasHeld && !layoutHolds(screen) && (key != Key::None || inGroup(screen))) focus = route(screen, items, focus, key);
}

// KEYBOARD ACTIVATION HAND-OFF (review 12-20): a page whose target screen keeps its own selection state (the mission markers) learns of an
// Enter/Space activation here, as the mouse path learns of a click from a pressed button; the owning screen takes it once.
struct Activated {
    const void* screen = nullptr;
    unsigned long messageId = 0;
};
inline Activated& activatedSlot() {
    static Activated a;
    return a;
}
inline void noteActivated(const void* screen, unsigned long messageId) { activatedSlot() = {screen, messageId}; }
inline bool takeActivated(const void* screen, unsigned long& messageId) {
    Activated& a = activatedSlot();
    if (!screen || a.screen != screen) return false;
    messageId = a.messageId;
    a = {};
    return true;
}

// The pause menu owns Tab, the arrows, Enter and Space while it is up with KeyboardMenus on: the mission's hotkey rows (HUD tab, camera
// scroll) must not also take the press.
inline bool menuOwnsKey(bool keyboardMenus, bool menuUp, bool navKey) { return keyboardMenus && menuUp && navKey; }

// A key the menu took stays the menu's until it comes up: closing the menu (Escape, Resume) in the same frame or while the key is held must not
// hand the same press to a hotkey row. `down` is the key's level this frame; call once per key per frame. `owns` is menuOwnsKey() for the
// state at the START of the frame.
inline bool keyStaysOwned(int key, bool owns, bool down) {
    static bool owned[256] = {};
    if (key < 0 || key >= 256) return owns;
    if (!down) owned[key] = false;
    else if (owns) owned[key] = true;
    return owned[key];
}

// Pages whose screen already drives the keyboard itself (Game Rules: arrows nudge sliders, Tab moves rows, Enter launches; Campaign Options
// keeps its own focus row, so Enter there must not also press the generic focus, which can sit on Back); the generic
// focus stays off there so a key never acts twice.
inline bool pageHasOwnKeyboard(const char* pageKey) {
    if (!pageKey) return false;
    static constexpr const char* kOwn[] = {"game.mcl_gamerules", "game.mcl_campaign_options"};
    for (const char* own : kOwn) {
        std::size_t n = 0;
        while (own[n]) ++n;
        std::size_t k = 0;
        while (k < n && pageKey[k] == own[k]) ++k;
        if (k == n) return true;
    }
    return false;
}

}  // namespace mc2::menufocus
