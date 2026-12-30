#ifndef LOGISTICS_BLANK_RECTS_H
#define LOGISTICS_BLANK_RECTS_H
// WHAT: the white rectangles of the owner's 11-28 mech bay / mech lab layout mockups, as dark BLANK panels.
// WHY: the owner cut those pieces away in Paint ("just replicate and replace it with blank for now"); each is an
// 800x600-canvas rect (x, y, w, h) measured from the mockup, painted over whatever the screen drew there.
// Pure data + one draw helper; the lab draws its selected weapon header above these masks.

#include "../GuiRuntime/GuiRuntime.h"

namespace mc2::logistics_blank {

struct Rect {
    float x, y, w, h;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

inline constexpr Rect kBay[] = {
    {355, 88, 179, 15},     // under ADD 'MECH / REMOVE 'MECH
    {343, 214, 191, 84},    // under the difficulty line
    {252, 550, 228, 15},    // help text tail
    {115, 550, 5, 33},      // BACK
    {680, 550, 8, 33},      // NEXT
    {543, 521, 257, 3},     // strip under the storage panel
};
inline constexpr Rect kLab[] = {
    {489, 59, 45, 45},      // right of REMOVE
    {422, 108, 112, 40},    // right of STRIP WEAPONS, below MAX ARMOR
    {357, 134, 65, 14},     // below STRIP WEAPONS
    {536, 114, 65, 21},
    {236, 488, 60, 32},     // the classic armor/heat readouts; their icons at x 217 stay (owner 12-03)
    {399, 490, 116, 36},
};

// Canvas transform as returned by aObject::getCanvasTransform; offsets as passed to the screen's render.
template <std::size_t N>
inline void blankRects(const Rect (&rects)[N], float sx, float sy, float ox, float oy, int xOffset, int yOffset)
{
    for (const Rect& r : rects)
        GuiRuntime::DrawUiRect((r.x + xOffset) * sx + ox, (r.y + yOffset) * sy + oy, r.w * sx, r.h * sy, 0xff000000, true);
}

} // namespace mc2::logistics_blank

#endif
