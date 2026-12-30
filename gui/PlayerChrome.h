// Quiet controls for pages that draw their own widgets: one painter for every screen. Dark faces in one thin line; check marks and arrows are
// the game's own art (mcl_options_1, MCUI_High1), resolved through UiDefs' ensureTexture, so a mod that replaces the atlas replaces them too.
#pragma once
struct ImDrawList;

namespace mc2::chrome {

struct Box {
    float x, y, w, h;
    constexpr bool contains(float u, float v) const { return x <= u && u < x + w && y <= v && v < y + h; }
};

// The EXPERIMENTAL / CLASSIC switch, in the 800x600 page canvas: the same place and size on the bay and the lab.
inline constexpr Box layout{104, 16, 150, 16};
inline constexpr float split = 102;   // the long label takes the wider half
constexpr Box half(int i) { return {layout.x + (i ? split : 0), layout.y, i ? layout.w - split : split, layout.h}; }

struct State {
    bool hot = false, down = false, off = false, selected = false, focus = false;
};

void button(Box, State, const char* label = nullptr, float pixels = 0, ImDrawList* = nullptr);
// Two-way switch: one thin steel edge, two dark recesses. `experimental` lights the left half, `focus` is 0, 1 or -1.
void toggle(bool experimental, bool enabled, int focus, float sx, float sy, float ox, float oy);
void check(Box, State, bool mixed = false, ImDrawList* = nullptr);
void slider(Box rail, Box thumb, State, ImDrawList* = nullptr);
float sliderEnd(float railHeight);   // width of the unlit end cap of a rail that high: the thumb travels between the caps
void scroll(Box track, Box thumb, State, ImDrawList* = nullptr);
void row(Box, State, ImDrawList* = nullptr);
void arrow(Box, bool down, ImDrawList* = nullptr);
void edit(Box, State, ImDrawList* = nullptr);
void dropdown(Box, State, bool open, ImDrawList* = nullptr);
void tooltip(Box, const char* text, float pixels, ImDrawList* = nullptr);
void panel(Box, ImDrawList* = nullptr);     // window frame: black field in one steel line
void corners(Box, ImDrawList* = nullptr);   // keyboard focus: four white brackets over black

}  // namespace mc2::chrome
