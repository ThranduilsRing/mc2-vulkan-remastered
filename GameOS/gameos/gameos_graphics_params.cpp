// gameos_graphics_params.cpp - HUD-scale + UI-canvas parameter state and
// accessors. GAMEOS-GRAPHICS-SPLIT-1 slice 5: moved verbatim from
// gameos_graphics.cpp; the state globals live HERE (extern-declared in
// gameos_graphics_internal.h for flushHUDBatch and the HUD record sites).
// Renderer size reached via gosRendererLogicalWidth/Height shims.

#include <algorithm>
#include "gameos_graphics_internal.h"

#include <cstdlib>
#include "Gates/gate.h"
#include "tune_mode_state.h"
#include "Gates/render_options.h"
#include "../../RenderCore/HudCanvasRemap.h"

float  s_hud_scale = 0.92f;  // RAlt+5 cycles
bool   s_hud_scale_active = false;  // gated: only shrink during mission
// When set, HUD draw calls recorded while it is on are tagged scaleExempt and
// are NOT shrunk by the bottom-band s_hud_scale transform in flushHUDBatch.
// Bracketed around the mouse cursor sprite and modal dialogs (quit prompt, etc.)
// so the HUD-fit shrink only ever moves the in-game HUD chrome -- never the
// pointer or a popup. Without this the cursor snapped from unscaled to 0.85x as
// it crossed the 60%-height centroid gate (jump-at-center + 0.9x drift) and
// dialogs straddling the gate tore at the seam.
bool   s_hud_scale_exempt = false;
bool   s_hud_world_fx = false;

// UI-ASPECT-ANCHOR-1: per-call canvas exemption. Default (-1) FOLLOWS the
// shrink-exempt bracket -- the existing exempt sites are the cursor, modal
// dialogs and world-anchored overlays (selection brackets / health bars /
// sensor rings), all of which must stay in full-surface space. A site that is
// shrink-exempt but WANTS the canvas remap (force-group bar: hit-tests via
// getMouseHudX) overrides with 0 around its draws; 1 forces exemption.
int    s_hud_canvas_exempt_mode = -1;

// UI-ASPECT-ANCHOR-1 canvas flags (defined up here, same reason as s_hud_scale:
// flushHUDBatch references them directly). See gos_SetUiCanvasActive below.
bool s_uiCanvasAssert  = false;  // set by front-end each frame
bool s_uiCanvasLatch   = false;  // last completed frame's assert
bool s_hudCanvasActive = false;  // sticky: mission HUD canvas (mission.cpp)


// ── UI-ASPECT-ANCHOR-1: 16:9 UI canvas ──────────────────────────────────────
// The legacy 800x600 UI historically stretched to the FULL window, distorting
// at non-16:9 aspects. The approved model: the UI lives on a 16:9 canvas (the
// accepted 1080p look). Wider displays center it with black flanks; narrower
// displays scale it down (letterbox). Front-end screens assert the canvas per
// frame (gos_SetUiCanvasActive from MainMenu/MissionBegin render); the flag
// auto-latches at flushHUDBatch so early-frame consumers (mouse normalize)
// use last frame's state, and MISSION frames — which never assert — fall back
// to the legacy full-surface behavior untouched (world pick unaffected).
void __stdcall gos_SetUiCanvasActive(bool on) { s_uiCanvasAssert = on; }
bool gos_IsUiCanvasActive() { return s_uiCanvasAssert || s_uiCanvasLatch; }
void __stdcall gos_SetHudCanvasActive(bool on) { s_hudCanvasActive = on; }
void __stdcall gos_SetHudCanvasExemptMode(int mode) { s_hud_canvas_exempt_mode = mode; }
int  __stdcall gos_GetHudCanvasExemptMode() { return s_hud_canvas_exempt_mode; }
mc2::HudSegmentSpec s_hud_segment_spec;
void __stdcall gos_SetHudSegmentBar(int count, int lit, unsigned litColor, unsigned emptyColor, unsigned backColor, int variant) {
    s_hud_segment_spec = { count, lit, variant, litColor, emptyColor, backColor };
}
int s_hud_text_group = 0;
void __stdcall gos_SetHudTextGroup(int group) { s_hud_text_group = group; }
void __stdcall gos_SetHudRosterStrip(int group, float fMechL, float fDiv, float fPortR, float fBlueTop, float mechFill, unsigned mechColor, unsigned mechEmpty, int forcedGap) {
    mc2::HudSegmentSpec& s = s_hud_segment_spec;
    s.strip = true; s.group = group; s.fMechL = fMechL; s.fDiv = fDiv; s.fPortR = fPortR; s.fBlueTop = fBlueTop;
    s.mechFill = mechFill; s.mechColor = mechColor; s.mechEmpty = mechEmpty; s.forcedGap = forcedGap;
}
float  g_hudPostOffsetFx = 0.0f, g_hudPostOffsetFy = 0.0f;
void __stdcall gos_SetHudPostOffset(float fx, float fy) { g_hudPostOffsetFx = fx; g_hudPostOffsetFy = fy; }

// Pure rect math: UI canvas inside w x h, from the shared canvas model. Returns
// true when the canvas differs from the full surface.
static bool computeUiCanvas(int w, int h, int* ox, int* oy, int* obw, int* obh)
{
    const mc2::HudCanvasRect r = mc2::uiCanvasRect(w, h);
    if (ox)  *ox  = r.x;
    if (oy)  *oy  = r.y;
    if (obw) *obw = r.w;
    if (obh) *obh = r.h;
    return (r.w != w || r.h != h);
}

bool __stdcall gos_ComputeUiCanvasBox(int w, int h, int* ox, int* oy, int* obw, int* obh)
{
    if (!gos_IsUiCanvasActive())
    {
        if (ox)  *ox  = 0;
        if (oy)  *oy  = 0;
        if (obw) *obw = w;
        if (obh) *obh = h;
        return false;
    }
    return computeUiCanvas(w, h, ox, oy, obw, obh);
}

// The mission HUD canvas on the part of the window the player can see: the one source for the box, the scale fit and the option panel.
static mc2::HudCanvasRect hudCanvasBoxOnVisible(int w, int h)
{
    float vl = 0.0f, vt = 0.0f, vr = 1.0f, vb = 1.0f;
    gos_GetVisibleRectFractions(&vl, &vt, &vr, &vb);
    return mc2::hudCanvasRect(w, h, vl, vr);
}

// Largest scale the bottom block can draw at before it leaves the visible span (centred on the canvas).
static float hudFitForScreen(int w, int h)
{
    float vl = 0.0f, vt = 0.0f, vr = 1.0f, vb = 1.0f;
    gos_GetVisibleRectFractions(&vl, &vt, &vr, &vb);
    const mc2::HudCanvasRect r = mc2::hudCanvasRect(w, h, vl, vr);
    return mc2::hudFitSpan(vl * static_cast<float>(w), vr * static_cast<float>(w),
                           static_cast<float>(r.x) + 0.5f * static_cast<float>(r.w), static_cast<float>(r.w));
}

// In-mission variant: active while the mission HUD asserts (mission.cpp sets
// gos_SetHudCanvasActive alongside gos_SetHudScaleActive). Kept separate from
// gos_ComputeUiCanvasBox on purpose — the mouse normalize must NOT go
// canvas-relative in mission (world pick spans the full drawable); mission HUD
// hit-tests go through gos_HudInverseMousePoint instead.
bool __stdcall gos_ComputeHudCanvasBox(int w, int h, int* ox, int* oy, int* obw, int* obh)
{
    // Tune mode replaces this canvas with the central viewport (flushHUDBatch), so its inverse must not apply either.
    const bool active = s_hudCanvasActive && !tune_mode::active();
    if (!active)
    {
        if (ox)  *ox  = 0;
        if (oy)  *oy  = 0;
        if (obw) *obw = w;
        if (obh) *obh = h;
        return false;
    }
    const mc2::HudCanvasRect r = hudCanvasBoxOnVisible(w, h);
    if (ox) *ox = r.x;
    if (oy) *oy = r.y;
    if (obw) *obw = r.w;
    if (obh) *obh = r.h;
    return r.w != w || r.h != h;
}

// HUD scale — clamped to [0.5, 1.0]. 1.0 disables the transform entirely.
// s_hud_scale itself is defined near the top of this file so flushHUDBatch()
// can reference it directly without a forward declaration dance.
void gos_SetHudScale(float s) {
    s = std::clamp(s, 0.5f, 1.0f);
    s_hud_scale = s;
}
float gos_GetHudScale() { return s_hud_scale; }

// Scale the bottom HUD block is drawn and hit-tested at: the dev scale times the player's UiScale step, held to the screen width.
float gos_GetHudScaleEffective() {
    return mc2::hudUiStepScale(mc2::options::current().uiScale, s_hud_scale,
                               hudFitForScreen(Environment.drawableWidth, Environment.drawableHeight));
}

// Percent (100 = the shipped look) an option step draws at on this screen, for the options panel.
int gos_GetUiScaleStepPercent(int option) {
    return mc2::hudScalePercent(mc2::hudUiStepScale(option, mc2::kHudBaseScale,
                                hudFitForScreen(Environment.drawableWidth, Environment.drawableHeight)));
}

// Forward of gos_HudInverseMousePoint: an authored logical point to where the HUD draws it, as fractions of the drawable.
void gos_HudForwardFraction(float& x, float& y) {
    const float sw = static_cast<float>(gosRendererLogicalWidth());
    const float sh = static_cast<float>(gosRendererLogicalHeight());
    if (sw <= 0.0f || sh <= 0.0f) return;
    const float scale = gos_GetHudScaleEffective();
    if (s_hud_scale_active && mc2::hudScaleActive(scale) && y >= sh * 0.60f) {
        x = mc2::hudAnchorForward(x, sw * 0.5f, scale);
        y = mc2::hudAnchorForward(y, sh, scale);
    }
    int bx = 0, by = 0, bw = 0, bh = 0;
    if (gos_ComputeHudCanvasBox(Environment.drawableWidth, Environment.drawableHeight, &bx, &by, &bw, &bh)) {
        const float dw = static_cast<float>(Environment.drawableWidth);
        const float dh = static_cast<float>(Environment.drawableHeight);
        x = x * (static_cast<float>(bw) / dw) + sw * (static_cast<float>(bx) / dw);
        y = y * (static_cast<float>(bh) / dh) + sh * (static_cast<float>(by) / dh);
    }
    x /= sw;
    y /= sh;
}

void gos_SetHudScaleActive(bool on) { s_hud_scale_active = on; }
bool gos_GetHudScaleActive()        { return s_hud_scale_active; }

// HUD-scale exemption: while set, HUD draw calls recorded are tagged scaleExempt
// and skip the bottom-band shrink in flushHUDBatch. Bracket the cursor sprite
// and modal dialogs so the HUD-fit shrink never moves the pointer or a popup.
void gos_SetHudScaleExempt(bool on) { s_hud_scale_exempt = on; }
bool gos_GetHudScaleExempt()        { return s_hud_scale_exempt; }
// World effects (gosFX, weapon bolts) that travel in the HUD tail: set while they are recorded.
void gos_SetHudWorldFx(bool on) { s_hud_world_fx = on; }

// Canvas part of the inverse alone: for chrome drawn canvas-remapped but not band-scaled (the pause panel).
void gos_HudCanvasInversePoint(float& x, float& y) {
    // UI-ASPECT-ANCHOR-1: invert the mission HUD-canvas remap (draw order is
    // shrink -> canvas, so the inverse is canvas -> shrink). Maps the
    // full-logical mouse point back into the pre-canvas authored space the
    // band/anchor math expects. Must stay in sync with the canvas block
    // in gosRenderer::flushHUDBatch().
    if (gosRendererLogicalWidth() > 0) {
        int bx = 0, by = 0, bw = 0, bh = 0;
        if (gos_ComputeHudCanvasBox(Environment.drawableWidth, Environment.drawableHeight,
                                    &bx, &by, &bw, &bh)) {
            const float dw = static_cast<float>(Environment.drawableWidth);
            const float dh = static_cast<float>(Environment.drawableHeight);
            const float fx = static_cast<float>(bw) / dw;
            const float fy = static_cast<float>(bh) / dh;
            const float lx = static_cast<float>(gosRendererLogicalWidth())  * (static_cast<float>(bx) / dw);
            const float ly = static_cast<float>(gosRendererLogicalHeight()) * (static_cast<float>(by) / dh);
            if (fx > 0.0f) x = (x - lx) / fx;
            if (fy > 0.0f) y = (y - ly) / fy;
        }
    }
}

void gos_HudInverseMousePoint(float& x, float& y) {
    gos_HudCanvasInversePoint(x, y);
    // Inverse of the single-anchor bottom-center HUD transform. Must stay in
    // sync with gosRenderer::flushHUDBatch() above.
    const float scale = gos_GetHudScaleEffective();
    if (!s_hud_scale_active || !mc2::hudScaleActive(scale) || gosRendererLogicalWidth() <= 0) return;
    const float sw = static_cast<float>(gosRendererLogicalWidth());
    const float sh = static_cast<float>(gosRendererLogicalHeight());
    if (y < mc2::hudRenderedBandTop(sh, scale)) return;
    x = mc2::hudAnchorInverse(x, sw * 0.5f, scale);
    y = mc2::hudAnchorInverse(y, sh, scale);
}



// LOAD-TRANSITION-DISPLAY-TRUTH-1: tiny accessor so GuiRuntime (which does
// not include gameos.hpp) can read the synchronously-updated drawable size.
void __stdcall gos_GetEnvironmentDrawableSize(int* w, int* h)
{
    if (w) *w = Environment.drawableWidth;
    if (h) *h = Environment.drawableHeight;
}
