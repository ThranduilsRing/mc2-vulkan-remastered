#pragma once
// Which HUD draw calls the mission 16:9 canvas remap moves, and where a point lands.
// Screen-space overlays that track the raw mouse (drag-select box, cursor) must stay in the
// full-surface space the mouse and the world pick use; chrome follows the canvas.
namespace mc2 {

// True when a recorded HUD call is left in full-surface space.
inline bool hudCallStaysFullSpace(bool hudCanvas, bool canvasExempt, bool fullDrawable) {
    return fullDrawable || (hudCanvas && canvasExempt);
}

// Logical-space x after the canvas remap: canvas box [bx, bx+bw] of a drawable dw wide, logical width lw.
inline float hudCanvasRemapX(float x, float lw, float dw, float bx, float bw) {
    return x * (bw / dw) + lw * (bx / dw);
}

} // namespace mc2
