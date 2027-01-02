/***************************************************************
 * FILENAME: UiDefs.h
 * DESCRIPTION: GameOS renderer for data/defs UI Editor FIT pages.
 *
 * AUTHOR: Unknown
 * CREATED: Unknown
 *
 * UPDATED BY: Methuselas
 * UPDATED: 2026-06-10
 *
 * CHANGES:
 * - Added runtime loader for typed GuiPage / Gui* blocks under data/defs.
 * - Added GameOS draw/update bridge for replacement logistics UI pages.
 ***************************************************************/

#ifndef MC2R_UI_DEFS_H
#define MC2R_UI_DEFS_H

#include <cmath>
#include <string>
#include <vector>
#include "ui_map_line.h"

class LogisticsScreen;

namespace UiDefs {

// Wheel movement for a scrolling list: one full notch moves one row. Small
// fractional deltas (touchpad, fine wheel, remote session) add up until a row
// is full and the remainder is kept; the remainder is dropped when the pointer
// leaves the list, the direction turns, or the page changes.
struct WheelRows {
    float rest = 0.0f;
    int direction = 0;   // -1 = up, 1 = down

    int add(float notches) {
        if (notches == 0.0f)
            return 0;
        const int dir = notches > 0.0f ? 1 : -1;
        if (direction != 0 && dir != direction)
            rest = 0.0f;
        direction = dir;
        rest += notches;
        const float whole = rest > 0.0f ? std::floor(rest + 1e-4f)
                                        : std::ceil(rest - 1e-4f);
        const int rows = static_cast<int>(whole);
        rest -= whole;
        if (std::fabs(rest) < 1e-4f)
            rest = 0.0f;
        return rows;
    }

    void reset() {
        rest = 0.0f;
        direction = 0;
    }
};

// Wheel delta in notches (>0 scrolls down toward later rows) from the one
// per-frame source, the engine's float wheel (SDL wheel.y, > 0 = away from the user).
inline float wheelNotches(float sdlWheelY) {
    return -sdlWheelY;
}

// A button takes the pointer only while it is drawn and no open drop-down covers it.
inline bool buttonTakesPointer(bool visible, bool overPopup, bool inside) {
    return visible && !overPopup && inside;
}

// Arrow keys are opt-in per list; a page that drives its own keyboard or the
// KeyboardMenus button focus keeps the keys.
inline bool listTakesArrowKeys(bool optedIn, bool pageOwnKeyboard, bool menuFocusActive) {
    return optedIn && !pageOwnKeyboard && !menuFocusActive;
}

// First/last row arrow keys may select: flagged rows (campaign group headers)
// are passed over.
inline int firstListRow(int count, const std::vector<unsigned char>& skipped) {
    for (int i = 0; i < count; ++i)
        if (i >= static_cast<int>(skipped.size()) || !skipped[static_cast<std::size_t>(i)])
            return i;
    return -1;
}

inline int lastListRow(int count, const std::vector<unsigned char>& skipped) {
    for (int i = count - 1; i >= 0; --i)
        if (i >= static_cast<int>(skipped.size()) || !skipped[static_cast<std::size_t>(i)])
            return i;
    return -1;
}

// Move a list selection by delta rows (one for an arrow, a page for Page
// Up/Down), passing over flagged rows. current < 0 means nothing is selected;
// the result is -1 only when no row can be selected.
inline int moveListSelection(int current, int count, int delta,
                             const std::vector<unsigned char>& skipped) {
    if (count <= 0)
        return -1;
    if (delta == 0)
        return current >= 0 && current < count &&
               (current >= static_cast<int>(skipped.size()) || !skipped[static_cast<std::size_t>(current)])
                   ? current : firstListRow(count, skipped);
    const int dir = delta > 0 ? 1 : -1;
    const int base = current >= 0 ? current : (dir > 0 ? -1 : count);
    for (long i = static_cast<long>(base) + delta;
         i >= 0 && i < count; i += dir) {
        const int row = static_cast<int>(i);
        if (row >= static_cast<int>(skipped.size()) || !skipped[static_cast<std::size_t>(row)])
            return row;
    }
    return dir > 0 ? lastListRow(count, skipped) : firstListRow(count, skipped);
}

// After a list's items change: lists that keep their place (save/load) keep
// the scroll clamped to the new length; every other list returns to the top.
inline int listScrollAfterItemsChange(int current, bool keepScroll, int itemCount, int visibleRows) {
    if (!keepScroll)
        return 0;
    const int maxScroll = itemCount > visibleRows ? itemCount - visibleRows : 0;
    return current < 0 ? 0 : current > maxScroll ? maxScroll : current;
}

bool gameOsUiDefsEnabled();
std::string replacementPathForLegacyFit(const char* legacyFitPath);
std::string replacementPathForEditorShell();

class GameOSPage {
public:
    GameOSPage();
    ~GameOSPage();

    GameOSPage(const GameOSPage&) = delete;
    GameOSPage& operator=(const GameOSPage&) = delete;

    bool load(const char* path);
    bool useSoloMissionFrame(int mountX, int mountY, bool modsPanel);
    void clear();
    void resetKeyboardFocus();

    bool isLoaded() const;
    const char* key() const;

    // True when the page declares legacyPassthrough = true in its GuiPage block.
    // LogisticsScreen::render() renders the full legacy element set first, then
    // this page as an overlay on top — used for screens where the legacy system
    // draws the real content (options sub-tabs, planet background, etc.).
    bool isLegacyPassthrough() const;

    // false when the page has rendered at least
    // once and emitted zero draw commands (non-passthrough). Owning screens
    // must then fail-soft to the legacy render path instead of black-clearing
    // over an empty page. True before the first render.
    bool lastRenderProducedOutput() const;

    // Overrides the display text of the element with the given key at runtime.
    // Works for GuiText and GuiButton elements. Returns false if key not found.
    bool setElementText(const std::string& key, const std::string& text);

    // Runtime text colour (ARGB) of a GuiText or GuiButton element, for every button state. False if key not found.
    bool setElementTextColor(const std::string& key, unsigned int argb);

    // Runtime grey-out of a defs-only button.
    bool setElementDisabled(const std::string& key, bool disabled);

    // Grey-out look only: draws the disabled state, the button stays clickable and focusable.
    bool setElementLookDisabled(const std::string& key, bool lookDisabled);

    // Short reason shown with the help text while the button is disabled.
    bool setElementHelpReason(const std::string& key, const std::string& reason);

    // Runtime show/hide of any element by key (e.g. the Mech Lab weapon-info
    // icons that swap with the selected component type). Returns false if the
    // key is not found.
    bool setElementVisible(const std::string& key, bool visible);
    // Absolute vertical shift from the authored position (page pixels); idempotent.
    bool setElementShiftY(const std::string& key, int shiftY);
    // Small-screen relayout: moves an element's rect (or its text rect) to an absolute page rect. The authored rects are
    // kept: getElementBaseRect returns them, restoreElementRects puts every moved element back.
    bool setElementRect(const std::string& key, long x, long y, long w, long h, bool textRect = false);
    bool getElementBaseRect(const std::string& key, long& x, long& y, long& w, long& h, bool textRect = false) const;
    void restoreElementRects();

    // Sets the texture path on a GuiImage element at runtime.
    // Clears the cached texture handle so it reloads on the next render frame.
    // Returns false if key not found.
    bool setElementTexture(const std::string& key, const std::string& texturePath);

    // Inject a runtime legacy texture manager texture node (e.g. a mission tac-map
    // built from a .pak by getMissionTGA) into an image element; 0 clears it.
    bool setElementTextureNode(const std::string& key, long textureNode);
    // Raw gos texture handle (e.g. a live video frame); bypasses the texture
    // manager. 0 clears the override so the element falls back to its texture.
    bool setElementGosTexture(const std::string& key, unsigned int gosHandle);
    // On-screen rect of an element (using the current page scale) so game code can
    // overlay dynamic content (e.g. mission-briefing objective markers) aligned to it.
    bool getElementScreenRect(const std::string& key, float& x, float& y, float& w, float& h);
    bool drawButtonArt(const std::string& key, float x, float y, float w, float h,
                       const char* label, int fontSize, bool pressed);
    // Every button update() hit-tests, as fractions (0..1) of the authored canvas, for the screen's UI map. Same message id,
    // visible and enabled state as the hit test reads; offsets as passed to update().
    void collectClickable(LogisticsScreen* target, int xOffset, int yOffset, std::vector<mc2::uimap::Item>& out) const;
    // Authored page-local rect of an element (800x600 logical units).
    bool getElementPageRect(const std::string& key, long& x, long& y, long& w, long& h) const;
    // page mirrors this legacy control section?
    bool coversLegacySection(const char* section) const;
    // kind ("Rect"/"Static"/"Text"/"Button") + index, prefix-agnostic.
    bool coversLegacyControl(const char* kind, int index) const;

    // File-backed image with an explicit texel sub-rect (uvX..uvW) and a
    // destination rect, for runtime-sized art like the encyclopedia weapon icon.
    bool setElementImageRegion(const std::string& key, const std::string& texturePath,
                               int uvX, int uvY, int uvW, int uvH,
                               int dstX, int dstY, int dstW, int dstH,
                               bool legacyUvSpace = false,
                               int uvSheet = 0);   // side of the square sheet the UVs were written for; 0 = the loaded texture's own size

    void update(LogisticsScreen* target, int xOffset = 0, int yOffset = 0);
    void render(int xOffset = 0, int yOffset = 0);
    bool inside(int x, int y, int xOffset = 0, int yOffset = 0) const;

    // When the owning screen renders its live legacy animObjects through the
    // aObject GUI bridge, the page's static GuiAnimation snapshots must not
    // also draw (they are the same art without playback).
    void setSuppressAnimationElements(bool suppress);

    // List-element runtime data binding (GuiList elements: e.g. the
    // multiplayer map list, mechbay drop list). The FIT describes the box
    // geometry and one item-row template (font/size/align/spacing); row
    // contents are game data and are owned by the screen, set here each
    // time they change. elementKey is the GuiList element's "key" field
    // (e.g. "game.mcl_mp_loadmap_list0.list.map").
    bool setListItems(const std::string& elementKey, const std::vector<std::string>& items);
    // Per-list opt-ins: arrow/page/home/end select rows, and list content
    // changes keep the scroll position (save/load lists).
    bool setListKeyboard(const std::string& elementKey, bool arrowKeys, bool keepScroll);
    // Rows arrow keys pass over (e.g. campaign group headers).
    bool setListSkippedRows(const std::string& elementKey, const std::vector<unsigned char>& skipped);
    // split text into the exact lines a row of this GuiList
    // wraps to at the CURRENT display scale (same font, size, and pixel width
    // the row renderer uses), so pre-wrapped items pushed via setListItems
    // never re-wrap inside their fixed-height row and overlap the next one.
    // '\n' = hard break; empty text yields one empty line. Returns false when
    // the element/fonts are unavailable (caller falls back to its own wrap).
    bool wrapListItemText(const std::string& elementKey, const std::string& text,
                          std::vector<std::string>& outLines);
    // Optional per-item text colors (ARGB), parallel to the items. Shorter than
    // the item list => trailing rows fall back to the element's text color.
    bool setListItemColors(const std::string& elementKey, const std::vector<unsigned int>& colors);
    int  getListItemCount(const std::string& elementKey) const;

    // GuiSlider value (0..maxValue). setSliderValue clamps; getSliderValue reads
    // the live value the user dragged to.
    bool setSliderValue(const std::string& elementKey, int value);
    int  getSliderValue(const std::string& elementKey) const;
    int  getListSelection(const std::string& elementKey) const;
    void setListSelection(const std::string& elementKey, int index);

    // Edit box runtime data binding (GuiEditBox elements).
    // buf is a persistent caller-owned char[bufSize] modified in place by ImGui.
    // getEditText / setEditText read/write the internal buffer.
    // isEditBoxFocused returns true while the widget has keyboard focus.
    // isAnyEditBoxFocused returns true if any edit box on this page is focused.
    // requestEditFocus causes SetKeyboardFocusHere to be called on next render.
    // True if this page has at least one visible GuiEditBox element.
    // Callers use this to suppress legacy aEdit renders that would otherwise
    // double-draw under the ImGui edit box window.
    bool hasEditBox() const;

    bool getEditText(const std::string& elementKey, std::string& text) const;
    bool setEditText(const std::string& elementKey, const std::string& text);
    bool isEditBoxFocused(const std::string& elementKey) const;
    bool isAnyEditBoxFocused() const;
    void requestEditFocus(const std::string& elementKey);

private:
    struct Impl;
    Impl* impl;
};

} // namespace UiDefs

#endif // MC2R_UI_DEFS_H
