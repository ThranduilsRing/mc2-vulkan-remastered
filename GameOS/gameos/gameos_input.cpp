#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <memory>

#include "gameos.hpp"
#include "gos_input.h"
#include "gos_render.h"  // declares the cursor-capture policy this file defines
#include "Gates/gate.h"
#include "Platform/Window.hpp"
#include "RenderCore/CursorMap.h"
#include "RenderCore/EdgePanReach.h"
#include "WindowInput.hpp"
#include "mc2fmt.h"
#ifdef MC2_IMGUI
#include "imgui.h"
#endif
#include "tune_mode_state.h"

// SMOKE-NO-CURSOR-STEAL-1 -----------------------------------------------------
// Automated launches (smoke / visual_verify / capture harness) used to steal the
// user's mouse: the window-creation mouse-grab clamps the pointer into the game
// window via Win32 ClipCursor, and the engine also warps the pointer outright
// (gos_SetMousePosition -> SDL_WarpMouseInWindow; e.g. the tutorial guiFrozen
// path recenters every frame). Both are pointless for an unattended run and
// interrupt whatever the user is doing in another window.
//
// Policy (evaluated once, cached):
//   MC2_NO_CURSOR_GRAB=1  -> suppressed (explicit, works interactively too)
//   MC2_NO_CURSOR_GRAB=0  -> NOT suppressed (escape hatch, even under smoke)
//   otherwise             -> suppressed iff MC2_SMOKE_MODE is set
// Interactive launches (neither var set) keep exactly today's behavior.
bool gos_CursorControlSuppressed()
{
    static int s_state = -1;
    if (s_state < 0) {
        if (mc2::gate::isNonEmpty<"MC2_NO_CURSOR_GRAB">()) {
            s_state = mc2::gate::get<"MC2_NO_CURSOR_GRAB">() ? 1 : 0;   // Lead0Def row: leading 0 -> 0, anything else -> 1
        } else {
            s_state = mc2::gate::get<"MC2_SMOKE_MODE">() ? 1 : 0;
        }
    }
    return s_state == 1;
}

// CURSOR-GRAB-FIX-1 -----------------------------------------------------------
// See the block comment in gos_render.h for the rule and the field bug.
//
// WHY THESE LIVE HERE, next to gos_CursorControlSuppressed(): this TU is in both
// the game and the editor build (the editor drops gos_render.cpp only), and none
// of this needs the render context -- just env and SDL window state. Keeping the
// whole policy in one place is deliberate: the previous shape had the offscreen
// decision in gos_render.cpp and the cursor decision here, and nothing made the
// two agree.

bool gos_WindowOffscreenRequested()
{
    // Cached: the variable is read many times per second on the grab path and
    // cannot change within a process. Same "set and not '0'" polarity as the
    // original graphics::window_offscreen_requested(), which now delegates here
    // so there is exactly ONE parse of MC2_WINDOW_OFFSCREEN in the engine.
    static int s_state = -1;
    if (s_state < 0) {
        s_state = mc2::gate::get<"MC2_WINDOW_OFFSCREEN">();
    }
    return s_state == 1;
}

bool gos_UnattendedRunRequested()
{
    return gos_CursorControlSuppressed() || gos_WindowOffscreenRequested();
}

// META4-CLOSE-1 ---------------------------------------------------------------
// "Do not touch my cursor" and "no human is at this machine" are DIFFERENT
// claims, and gos_UnattendedRunRequested() conflates them because
// gos_CursorControlSuppressed() is true for a bare MC2_NO_CURSOR_GRAB=1.
//
// That flag is documented in three places as a user-facing INTERACTIVE option
// (docs/tier1_env_vars.md, docs/gameplay-driver.md's windowed recipe, and
// RendererFeatureRegistry.h: "=1 forces it on for an interactive launch").
// Keying window styles and the crash dialog on the union made that
// documentation false: a player who set it to play without a cursor clamp got
// WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW -- no taskbar button, no Alt-Tab entry,
// a window that refuses keyboard focus -- plus a silently suppressed crash
// dialog and a forced fast-exit.
//
// So: only the two intents that mean "there is no window a user could be
// looking at" answer this one.
//
//   MC2_WINDOW_OFFSCREEN -- the window is parked at (-32000,-32000), on no
//     monitor. Giving THAT an Alt-Tab entry is the trap CURSOR-GRAB-FIX-1
//     closed: the user Alt-Tabs, and his keystrokes disappear into a window he
//     cannot see. Still covered, so that fix is not reopened.
//   MC2_SMOKE_MODE -- a harness run by definition.
//
// Dropping the bare MC2_NO_CURSOR_GRAB arm costs NO coverage, and that is a
// property of the harness, not a hope: scripts/smoke_lib/nofocus.py:230-253 is
// the single launch chokepoint (enforced by scripts/check-background-launch.py)
// and it either sets MC2_WINDOW_OFFSCREEN=1 alongside MC2_NO_CURSOR_GRAB=1, or
// RAISES DesktopOccupancyRefused, or has already returned early because
// MC2_HARNESS_ALLOW_FOREGROUND=1 declared a user-present session. There is no
// path through it that reaches the engine with MC2_NO_CURSOR_GRAB alone.
//
// KNOWN AND DELIBERATE: MC2_SMOKE_MODE is taken at face value, so a
// user-present session that also asks for smoke mode still gets the unattended
// styles. That is the caller stating two things at once, not a gap.
bool gos_NoUserPresentRequested()
{
    static int s_state = -1;
    if (s_state < 0) {
        s_state = (gos_WindowOffscreenRequested() ||
                   mc2::gate::get<"MC2_SMOKE_MODE">()) ? 1 : 0;
    }
    return s_state == 1;
}

bool gos_WindowUserVisible(SDL_Window* window)
{
    if (!window)
        return false;

    const Uint32 flags = SDL_GetWindowFlags(window);
    if (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))
        return false;

    int wx = 0, wy = 0, ww = 0, wh = 0;
    SDL_GetWindowPosition(window, &wx, &wy);
    SDL_GetWindowSize(window, &ww, &wh);
    if (ww <= 0 || wh <= 0)
        return false;

    int numDisplays = 0;
    std::unique_ptr<SDL_DisplayID, decltype(&SDL_free)> displays(SDL_GetDisplays(&numDisplays), SDL_free);
    if (numDisplays <= 0) {
        // Cannot enumerate displays -> cannot prove invisibility. Answer
        // "visible" so an SDL hiccup never silently disables the grab for a
        // player who IS looking at the window. The intent gates in
        // gos_CursorCaptureForbidden() and the on-no-monitor ClipCursor
        // failsafe in gos_render.cpp both still hold in that case.
        return true;
    }

    const SDL_Rect winRect = { wx, wy, ww, wh };
    for (int i = 0; i < numDisplays; ++i) {
        SDL_Rect bounds;
        if (!SDL_GetDisplayBounds(displays.get()[i], &bounds))
            continue;
        if (SDL_HasRectIntersection(&winRect, &bounds) == true)
            return true;
    }
    // The window is mapped but lands on no display -- e.g. parked at
    // (-32000,-32000) by MC2_WINDOW_OFFSCREEN. Nobody can see it, so nobody
    // consented to it owning the pointer.
    return false;
}

bool gos_CursorCaptureForbidden(SDL_Window* window, const char** reason)
{
    const char* why = nullptr;
    if (gos_CursorControlSuppressed())
        why = "MC2_NO_CURSOR_GRAB / MC2_SMOKE_MODE";
    else if (gos_WindowOffscreenRequested())
        why = "MC2_WINDOW_OFFSCREEN";
    else if (!window)
        why = "no window";
    else if (!gos_WindowUserVisible(window))
        why = "window is hidden, minimized or on no display";
    else if (!mc2::platform::WindowOwnsForeground(window))
        why = "window does not own the foreground";
    if (reason)
        *reason = why;
    return why != nullptr;
}

// MC2_VK_PICK_PROBE test hook: inject a synthetic raw SDL mouse point (window-
// points space) so the pick probe can drive the exact production normalize path.
namespace input { void setMouseInfoRaw(float x, float y); }
static int s_testLeftButton = -1;   // gos_TestSetLeftButton: forced left button status, -1 = real
static int s_testLeftButtonForMouseInfo() { return s_testLeftButton; }
void gos_TestSetRawMouse(float winPtX, float winPtY)
{
    input::setMouseInfoRaw(winPtX, winPtY);
}

void __stdcall gos_StopScreenTextInput();
static bool s_screenTextInputActive = false;
static SDL_Window* s_screenTextInputWindow = nullptr;
static Uint64 s_screenTextInputTouch = 0;

// gos_GetMouseInfo is polled once per frame. Every output pointer is optional (pass null to skip it).
//   position  normalised 0..1 across the active UI canvas
//   delta     pointer movement in window points, clamped to the window size
//   wheel     vertical wheel movement
//   buttons   one bit per slot: 0 left, 1 middle, 2 right, 3 X1, 4 X2
static mc2::CursorMap mouseCanvasMap(int winW, int winH)
{
    const int dw = Environment.drawableWidth > 0 ? Environment.drawableWidth : winW;
    const int dh = Environment.drawableHeight > 0 ? Environment.drawableHeight : winH;
    int bx, by, bw, bh;
    if (!tune_mode::activeSceneRect(dw, dh, bx, by, bw, bh)) {
        if (gos_IsUiCanvasActive())
            gos_ComputeUiCanvasBox(dw, dh, &bx, &by, &bw, &bh);
        else
            gos_Compute43Box(dw, dh, &bx, &by, &bw, &bh);
    }

    return mc2::makeCursorMap(1.0f, 1.0f, bx, by, bw, bh, dw, dh, winW, winH);
}

// The inverse of what gos_GetMouseInfo does to a scripted point: where, as a fraction of the window, a point
// at (cx, cy) on the authored canvas (0..1) has to be clicked to land there.
void input::canvasToWindowFraction(float cx, float cy, float* fx, float* fy)
{
    int winW = Environment.drawableWidth, winH = Environment.drawableHeight;
    if (SDL_Window* const window = graphics::getSDLWindow()) SDL_GetWindowSize(window, &winW, &winH);
    if (winW <= 0) winW = Environment.drawableWidth;
    if (winH <= 0) winH = Environment.drawableHeight;
    if (winW <= 0 || winH <= 0) { *fx = cx; *fy = cy; return; }
    const auto canvas = mouseCanvasMap(winW, winH);
    *fx = canvas.x(cx) / static_cast<float>(winW);
    *fy = canvas.y(cy) / static_cast<float>(winH);
}

void gos_GetEdgePanInsets(float* left, float* right, float* top, float* bottom)
{
    float in[4] = {0, 0, 0, 0};
    if (SDL_Window* const window = graphics::getSDLWindow()) {
        int wx = 0, wy = 0, ww = 0, wh = 0;
        SDL_Rect d{};
        SDL_GetWindowPosition(window, &wx, &wy);
        SDL_GetWindowSize(window, &ww, &wh);
        if (ww > 0 && wh > 0 && SDL_GetDisplayBounds(SDL_GetDisplayForWindow(window), &d)) {
            const auto e = mc2::edgePanInsets(wx, wy, ww, wh, d.x, d.y, d.w, d.h);
            // Fractions of the window, so this layer never reads the logical canvas size (res-aspect contract RULE B).
            in[0] = e.left / ww; in[1] = e.right / ww; in[2] = e.top / wh; in[3] = e.bottom / wh;
        }
    }
    if (left) *left = in[0];
    if (right) *right = in[1];
    if (top) *top = in[2];
    if (bottom) *bottom = in[3];
}

// The visible-area query only changes when the window moves, resizes or changes display; the event loop marks it stale.
static bool s_visibleStale = true;
static float s_visible[4] = {0, 0, 1, 1};
void gos_InvalidateVisibleRect() { s_visibleStale = true; }

void gos_GetVisibleRectFractions(float* left, float* top, float* right, float* bottom)
{
    if (s_visibleStale) {
        s_visible[0] = 0; s_visible[1] = 0; s_visible[2] = 1; s_visible[3] = 1;
        if (SDL_Window* const window = graphics::getSDLWindow()) {
            int wx = 0, wy = 0, ww = 0, wh = 0;
            SDL_Rect d{};
            SDL_GetWindowPosition(window, &wx, &wy);
            SDL_GetWindowSize(window, &ww, &wh);
            if (ww > 0 && wh > 0 && SDL_GetDisplayBounds(SDL_GetDisplayForWindow(window), &d)) {
                const auto v = mc2::visibleWindowFractions(wx, wy, ww, wh, d.x, d.y, d.w, d.h);
                s_visible[0] = v.left; s_visible[1] = v.top; s_visible[2] = v.right; s_visible[3] = v.bottom;
            }
        }
        s_visibleStale = false;
    }
    if (left) *left = s_visible[0];
    if (top) *top = s_visible[1];
    if (right) *right = s_visible[2];
    if (bottom) *bottom = s_visible[3];
}

// Bit n is set while mouse slot n is pressed or held; a scripted left-button override replaces bit 0.
static DWORD buttonMask(const input::MouseInfo& info)
{
    DWORD mask = 0;
    for (int slot = 0; slot < input::MouseInfo::NUM_BUTTONS; ++slot) {
        const auto state = info.button_state_[slot];
        if (state == input::KS_PRESSED || state == input::KS_HELD)
            mask |= DWORD{1} << slot;
    }
    const int forced = s_testLeftButtonForMouseInfo();   // scripted click: HUD buttons read this, not gos_GetKeyStatus
    if (forced >= 0) {
        const bool leftDown = forced == KEY_PRESSED || forced == KEY_HELD;
        mask = (mask & ~1u) | (leftDown ? 1u : 0u);
    }
    return mask;
}

void __stdcall gos_GetMouseInfo( float* pXPosition, float* pYPosition, int* pXDelta, int* pYDelta, int* pWheelDelta, DWORD* pButtonsPressed )
{
    if (s_screenTextInputActive && SDL_GetTicks() - s_screenTextInputTouch > 100)
        gos_StopScreenTextInput();
    // MOUSE-DPI-COORD (BUG-A fix): normalize the raw mouse by the SDL WINDOW size
    // (logical points), NOT the physical drawable. SDL guarantees mouse-motion
    // event coords (event->motion.x, stored in mi->x_) are in the same coordinate
    // space as SDL_GetWindowSize (window points). Under HiDPI (4K @225%: drawable
    // 3840 vs window 1707) those diverge, and the previous drawable divisor
    // compressed the mouse into the top-left 44% of the pick canvas -> the whole
    // world/object pick chain (findObjectByMouse compares against object screen
    // bboxes authored in the LOGICAL viewMulX==window space) resolved far from the
    // cursor. Dividing by the window size makes getMouseX an identity on the SDL
    // window point (norm*viewMulX == mi->x_ when window==viewMul canvas), so the
    // pick is DPI/resolution independent. When window==drawable (scale 1.0, the
    // old fullscreen/1920 config) this reduces to the previous behaviour exactly.
    int winW = Environment.drawableWidth, winH = Environment.drawableHeight;
    if (SDL_Window* const window = graphics::getSDLWindow()) SDL_GetWindowSize(window, &winW, &winH);
    if (winW <= 0) winW = Environment.drawableWidth;
    if (winH <= 0) winH = Environment.drawableHeight;
    const float w = static_cast<float>(winW);
    const float h = static_cast<float>(winH);
    const input::MouseInfo* mi = input::getMouseInfo();

    const auto canvas = mouseCanvasMap(winW, winH);
    if (pXPosition) *pXPosition = canvas.inverseX(mi->x_);
    if (pYPosition) *pYPosition = canvas.inverseY(mi->y_);

    // MC2_MOUSE_RECON: env-gated one-shot-ish confirm log. Prints the raw mouse,
    // both candidate denominators, and the resulting normalized coord so the
    // logical-vs-drawable divergence (the dead-zone root cause) is visible in a
    // pasted console log. Throttled to "moved > 8px" to avoid flooding.
    if (false)
    {
        static float s_lastX = -1.0f, s_lastY = -1.0f;
        const float dx = mi->x_ - s_lastX, dy = mi->y_ - s_lastY;
        if (dx*dx + dy*dy > 64.0f)
        {
            s_lastX = mi->x_; s_lastY = mi->y_;
            mc2::fmt::print_out("[MOUSE_RECON v1] raw=({:.0f},{:.0f}) logical=({:d}x{:d}) drawable=({:d}x{:d}) norm_logical=({:.3f},{:.3f}) norm_drawable=({:.3f},{:.3f})\n", mi->x_, mi->y_, mc2::fmt::as_i32(Environment.screenWidth), mc2::fmt::as_i32(Environment.screenHeight), mc2::fmt::as_i32(Environment.drawableWidth), mc2::fmt::as_i32(Environment.drawableHeight), mi->x_ / w, mi->y_ / h, mi->x_ / static_cast<float>(Environment.drawableWidth), mi->y_ / static_cast<float>(Environment.drawableHeight));
        }
    }

    // MC2_INPUT_SCRIPT: the scripted player owns the pointer once it has moved it (normalised space, as reported below)
    {
        float snx, sny;
        if (input::scriptMouseNorm(&snx, &sny)) {
            // Script points use the full display, like physical input above.
            if (pXPosition) *pXPosition = canvas.inverseX(snx * w);
            if (pYPosition) *pYPosition = canvas.inverseY(sny * h);
        }
    }

    if (pXDelta != nullptr)
        *pXDelta = static_cast<int>(std::clamp(mi->rel_x_, -w, w));
    if (pYDelta != nullptr)
        *pYDelta = static_cast<int>(std::clamp(mi->rel_y_, -h, h));
    if (pWheelDelta != nullptr)
        *pWheelDelta = static_cast<int>(mi->wheel_vert_);

    if (pButtonsPressed)
        *pButtonsPressed = buttonMask(*mi);
}

void __stdcall gos_SetMousePosition(float XPosition, float YPosition) {
    // SMOKE-NO-CURSOR-STEAL-1 + CURSOR-GRAB-FIX-1: never warp the OS pointer
    // under automation OR when the window is not user-visible. A warp is the
    // same theft as a clip -- the tutorial guiFrozen path recenters the pointer
    // EVERY FRAME -- and the old gos_CursorControlSuppressed()-only test let it
    // through for an MC2_WINDOW_OFFSCREEN run.
    SDL_Window* const window = graphics::getSDLWindow();
    if (gos_CursorCaptureForbidden(window, nullptr))
        return;
    if (window) {
        // The incoming position is 0..1, the form gos_GetMouseInfo returns, so scale by the same
        // SDL window size in points that the warp and mouse events use. The drawable size is larger
        // on HiDPI and would put the pointer off by that factor.
        int winW = Environment.drawableWidth, winH = Environment.drawableHeight;
        SDL_GetWindowSize(window, &winW, &winH);
        if (winW <= 0) winW = Environment.drawableWidth;
        if (winH <= 0) winH = Environment.drawableHeight;
        const auto canvas = mouseCanvasMap(winW, winH);
        mc2::platform::WarpCursor(window, canvas.x(XPosition), canvas.y(YPosition));
    }
}

namespace {
bool imguiOwnsTextInput()
{
#ifdef MC2_IMGUI
    return ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
#else
    return false;
#endif
}

SDL_Rect screenTextInputArea(int left, int top, int right, int bottom)
{
    int winW = 0, winH = 0;
    SDL_Window* const window = graphics::getSDLWindow();
    if (!window || !SDL_GetWindowSize(window, &winW, &winH)) return SDL_Rect{left, top, right - left, bottom - top};
    const auto canvas = mouseCanvasMap(winW, winH);
    const float logicalW = Environment.screenWidth > 0 ? static_cast<float>(Environment.screenWidth) : 800.0f;
    const float logicalH = Environment.screenHeight > 0 ? static_cast<float>(Environment.screenHeight) : 600.0f;
    SDL_Rect area{static_cast<int>(canvas.x(left / logicalW)), static_cast<int>(canvas.y(top / logicalH)),
                  static_cast<int>((right - left) / logicalW * canvas.sx), static_cast<int>((bottom - top) / logicalH * canvas.sy)};
    if (area.w < 1) area.w = 1;
    if (area.h < 1) area.h = 1;
    return area;
}
}

void __stdcall gos_StartScreenTextInput( int left, int top, int right, int bottom )
{
    SDL_Window* const window = graphics::getSDLWindow();
    if (!window) return;
    const SDL_Rect area = screenTextInputArea(left, top, right, bottom);
    (void)SDL_SetTextInputArea(window, &area, 0);
    s_screenTextInputTouch = SDL_GetTicks();
    if (s_screenTextInputActive || !SDL_StartTextInput(window)) return;
    s_screenTextInputActive = true;
    s_screenTextInputWindow = window;
    mc2::fmt::print_out("text input start x={:d} y={:d} w={:d} h={:d}\n", area.x, area.y, area.w, area.h);
}

void __stdcall gos_StopScreenTextInput()
{
    if (!s_screenTextInputActive) return;
    s_screenTextInputActive = false;
    SDL_Window* const window = s_screenTextInputWindow ? s_screenTextInputWindow : graphics::getSDLWindow();
    s_screenTextInputWindow = nullptr;
    if (window && !imguiOwnsTextInput())
        (void)SDL_StopTextInput(window);
    mc2::fmt::print_out("text input stop\n");
}

DWORD __stdcall gos_GetKey() { return mc2::platform::GetKey(); }

const char* __stdcall gos_DescribeKey(DWORD code) {
    return mc2::platform::DescribeKey(code);
}

void __stdcall gos_KeyboardFlush() { mc2::platform::KeyboardFlush(); }

void gos_TestSetLeftButton(int gosKeyStatus) { s_testLeftButton = gosKeyStatus; }

gosEnum_KeyStatus __stdcall gos_GetKeyStatus(gosEnum_KeyIndex index)
{
    if (s_testLeftButton >= 0 && index == KEY_LMOUSE)
        return static_cast<gosEnum_KeyStatus>(s_testLeftButton);
    return static_cast<gosEnum_KeyStatus>(mc2::platform::GetKeyStatus(static_cast<int>(index)));
}
