#pragma once
// Hit-testing under an open drop-down list. Pure (standard library only) so tests/unit pins it.
// WHY: a list draws over the controls beneath it. While the pointer is inside the open list those controls must not hover (the
// click there is the list's), or the rows behind an open list light up as the pointer moves down its entries (player 12-06,
// Game Rules). Shared by the defs GuiCombo popup (gui/UiDefs.cpp) and the Game Rules difficulty list (code/gamerulesdialog.cpp).
namespace mc2::dropdown {

template <class Rect>
bool contains(const Rect& r, float x, float y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

// The pointer is over the open list: the controls beneath take no hover.
template <class Rect>
bool overList(bool open, const Rect& list, float x, float y) {
    return open && contains(list, x, y);
}

// True when the open list covers any part of `control`: it must not hover, click or show its value meanwhile.
template <class Rect>
bool covers(bool open, const Rect& list, const Rect& control) {
    return open && control.x < list.x + list.w && list.x < control.x + control.w && control.y < list.y + list.h && list.y < control.y + control.h;
}

// The click at (x, y) lands outside a list that was open before this frame's clicks, so it closes the list. The click that opened the
// list is not one: on the same frame it also sits outside (the Game Rules level list opened and closed again on one click, 12-06).
template <class Rect>
bool outsideClick(bool openBeforeThisFrame, const Rect& list, bool onHeader, float x, float y) {
    return openBeforeThisFrame && !onHeader && !overList(true, list, x, y);
}

}  // namespace mc2::dropdown
