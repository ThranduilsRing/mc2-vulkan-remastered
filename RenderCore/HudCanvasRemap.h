#pragma once
// The mission HUD canvas: a 16:9 block, bottom-anchored and horizontally centred on the part of the
// window the player can see, plus the forward/inverse remap of surface points through it.
// One source for the HUD draw remap, the HUD mouse inverse and the unit tests.
// Every point the HUD draws AND every point a click is tested against goes through this file. A second formula for "where is the HUD"
// anywhere else is a bug, even if it gives the same numbers today.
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

// The front-end/loading (UI) canvas: whole window between 16:10 and 16:9 (inclusive), a centred 16:10 block on
// taller windows and a centred 16:9 block on wider ones.
inline HudCanvasRect uiCanvasRect(int w, int h) {
    int cw = w, ch = h;
    if (w > 0 && h > 0) {
        if (w * 10 < h * 16) { cw = w; ch = (w * 10) / 16; }
        else if (w * 9 > h * 16) { ch = h; cw = (h * 16) / 9; }
    }
    return { (w - cw) / 2, (h - ch) / 2, cw, ch };
}

// Canvas a frame draws through: an asserted UI canvas wins even where it fills the whole window (16:10, 16:9),
// so the bottom-anchored mission HUD canvas never captures loading doors or menus; otherwise the HUD canvas
// when active, else the full surface.
inline HudCanvasRect frameCanvasRect(int w, int h, bool uiCanvasActive, bool hudCanvasActive,
                                     float visLeft = 0.0f, float visRight = 1.0f) {
    if (uiCanvasActive) return uiCanvasRect(w, h);
    if (hudCanvasActive) return hudCanvasRect(w, h, visLeft, visRight);
    return { 0, 0, w, h };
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

// ---- Player option UiScale (0 75%, 1 100%, 2 Large, 3 Largest) ---------------------------------------------------
// The bottom HUD block is drawn about the bottom-centre of the canvas; 100% is the shipped look (kHudBaseScale).
// Largest is the biggest block that stays on the visible part of the screen, capped at 150%; Large is 125% or, where
// less fits, halfway between 100% and Largest, so no two steps share a size. Draw (flushHUDBatch) and hit-test
// (gos_HudInverseMousePoint) both go through these.
inline constexpr float kHudBaseScale = 0.92f;

// Largest scale at which a block of width boxW centred at boxCentre stays inside the visible span [spanL, spanR].
inline float hudFitSpan(float spanL, float spanR, float boxCentre, float boxW) {
    const float half = std::min(boxCentre - spanL, spanR - boxCentre);
    return (boxW > 0.0f && half * 2.0f > boxW) ? half * 2.0f / boxW : 1.0f;
}

// The scale an option step draws at: base is the 100% scale, fit the largest scale the screen holds.
inline float hudUiStepScale(int option, float base, float fit) {
    const float largest = std::max(base, std::min(1.5f * base, fit));
    switch (option) {
    case 0: return 0.75f * base;
    case 2: return std::min(1.25f * base, 0.5f * (base + largest));
    case 3: return largest;
    default: return base;
    }
}

// A scale as the percent the player sees (100 = the shipped look).
inline int hudScalePercent(float scale) { return static_cast<int>(scale / kHudBaseScale * 100.0f + 0.5f); }

// Scale about an anchor (the bottom-centre of the screen) and its inverse.
inline float hudAnchorForward(float v, float anchor, float s) { return anchor + (v - anchor) * s; }
inline float hudAnchorInverse(float v, float anchor, float s) { return anchor + (v - anchor) / s; }

// First screen row the scaled band covers: the band is the bottom 40% of the layout (sh*0.60 and below).
inline float hudRenderedBandTop(float sh, float s) { return sh + (sh * 0.60f - sh) * s; }

// A drawn point (logical space, after the canvas inverse) to the authored point it is over. In the drawn band it is the
// anchor inverse. Above the drawn band it is unchanged, except when the scale is below 1: the strip between the authored
// band top (0.60 sh) and the drawn band top has no band drawn on it, so it maps to just above 0.60 sh (ground, no widget).
inline void hudInversePoint(float& x, float& y, float sw, float sh, float s) {
    const float drawnTop = hudRenderedBandTop(sh, s);
    const float authoredTop = sh * 0.60f;
    if (y < drawnTop) {
        if (y >= authoredTop) y = authoredTop - 1.0f;
        return;
    }
    x = hudAnchorInverse(x, sw * 0.5f, s);
    y = hudAnchorInverse(y, sh, s);
}

// True when the scale changes anything (1.0 leaves the HUD untouched).
inline bool hudScaleActive(float s) { return s < 0.999f || s > 1.001f; }

// Loading can still draw the front end after the mission has enabled HUD scaling.
inline bool hudFrameUsesMissionScale(bool missionHud, bool frontEnd, float scale) {
    return missionHud && !frontEnd && hudScaleActive(scale);
}

} // namespace mc2
