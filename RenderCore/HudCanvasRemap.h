#pragma once
// The mission HUD canvas: a 16:9 block, bottom-anchored and horizontally centred on the part of the
// window the player can see, plus the forward/inverse remap of surface points through it.
// One source for the HUD draw remap, the HUD mouse inverse and the unit tests.
// Screen-space overlays that track the raw mouse (drag-select box, cursor) stay in full-surface
// space; chrome follows the canvas.
#include <algorithm>

namespace mc2 {

struct HudCanvasRect { int x, y, w, h; };

// 16:9 canvas fitted into a w x h surface; vis* are the visible fractions of the surface width
// (0..1; the window clipped to its display). Wider than 16:9 centres in the visible span and keeps
// the whole canvas on the surface; narrower than 16:9 uses the full width.
inline HudCanvasRect hudCanvasRect(int w, int h, float visLeft = 0.0f, float visRight = 1.0f) {
    int cw = w, ch = h;
    if (w > 0 && h > 0) {
        cw = (h * 16) / 9;
        ch = h;
        if (cw > w) { cw = w; ch = (w * 9) / 16; }
    }
    const int vl = std::clamp(static_cast<int>(visLeft * static_cast<float>(w) + 0.5f), 0, w);
    const int vr = std::clamp(static_cast<int>(visRight * static_cast<float>(w) + 0.5f), vl, w);
    int ox = vl + ((vr - vl) - cw) / 2;
    ox = std::clamp(ox, 0, std::max(0, w - cw));
    return { ox, h - ch, cw, ch };
}

// True when a recorded HUD call is left in full-surface space.
inline bool hudCallStaysFullSpace(bool hudCanvas, bool canvasExempt, bool fullDrawable) {
    return fullDrawable || (hudCanvas && canvasExempt);
}

// Logical-space coordinate after the canvas remap along one axis: canvas span [b, b+bs] of a drawable
// dr wide, logical extent lg.
inline float hudCanvasRemap(float v, float lg, float dr, float b, float bs) {
    return v * (bs / dr) + lg * (b / dr);
}
// Inverse of hudCanvasRemap.
inline float hudCanvasInverse(float v, float lg, float dr, float b, float bs) {
    const float f = bs / dr;
    return f > 0.0f ? (v - lg * (b / dr)) / f : v;
}

} // namespace mc2
