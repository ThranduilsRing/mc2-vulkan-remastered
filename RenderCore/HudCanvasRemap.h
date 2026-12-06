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

// Inverse of hudCanvasRemapX for a point already remapped: full-drawable logical x back to the authored canvas x.
inline float hudCanvasUnmapX(float x, float lw, float dw, float bx, float bw) {
    return bw > 0.0f ? (x - lw * (bx / dw)) / (bw / dw) : x;
}

// ---- Player option UiScale (0 75%, 1 100%, 2 125%, 3 150%) -------------------------------------------------------
// The bottom HUD block is drawn about the bottom-centre of the screen; 100% is the shipped look (kHudBaseScale),
// the other steps multiply it. Draw (flushHUDBatch) and hit-test (gos_HudInverseMousePoint) both go through these.
inline constexpr float kHudBaseScale = 0.92f;

inline float hudUiScaleFactor(int option) {
    static constexpr float kFactors[] = {0.75f, 1.0f, 1.25f, 1.5f};
    return option >= 0 && option < 4 ? kFactors[option] : 1.0f;
}

// The block spans the HUD canvas box, so it may grow until it fills the drawable width; beyond that it would leave the screen.
inline float hudFitScale(float requested, float drawableW, float boxW) {
    const float fit = (boxW > 0.0f && drawableW > boxW) ? drawableW / boxW : 1.0f;
    return requested > fit ? fit : requested;
}

// Scale about an anchor (the bottom-centre of the screen) and its inverse.
inline float hudAnchorForward(float v, float anchor, float s) { return anchor + (v - anchor) * s; }
inline float hudAnchorInverse(float v, float anchor, float s) { return anchor + (v - anchor) / s; }

// First screen row the scaled band covers: the band is the bottom 40% of the layout (sh*0.60 and below).
inline float hudRenderedBandTop(float sh, float s) { return sh + (sh * 0.60f - sh) * s; }

// True when the scale changes anything (1.0 leaves the HUD untouched).
inline bool hudScaleActive(float s) { return s < 0.999f || s > 1.001f; }

} // namespace mc2
