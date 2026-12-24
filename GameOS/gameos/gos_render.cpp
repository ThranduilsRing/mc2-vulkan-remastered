#include "Platform/Memory.hpp"
#include "gos_render.h"
#include "gos_display_pick.h"
#include "window_mode.h"
#include "present_surface_policy.h"
#include "fullscreen_transition.h"
#include "early_cfg.h"
#include "gameos.hpp"   // Environment.fullScreen
#include "loading_pump_meter.h"
#include "load_scope.h"
#include "load_status.h"
#include "gos_smoke.h"
#include "mc2fmt.h"
#include "utils/Image.h"

#ifdef PLATFORM_WINDOWS
#include "Platform/win32/NativeWindow.hpp"
#include <SDL3/SDL_properties.h>
#endif
#include "Platform/Window.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <SDL3/SDL.h>
#include "utils/mc2log.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // raw<>()
#include "mc2fmt.h"
#include "diagnostic_trace.h"
#include "present_thread_wait.h"
#include "engine_present_vk.h"
#include "present_thread.h"
#include <string_view>
#include "gos_crashbundle.h"
#include "hung_watch.h"
#include <string>
#include <atomic>
#include <chrono>
#include <thread>

extern std::atomic<uint32_t> g_mc2FrameCounter;   // gameosmain.cpp; global scope (the stall watchdog below sits in namespace graphics)

// The one live SDL window; other translation units reach it through graphics::getSDLWindow().
SDL_Window* g_sdl_window = nullptr;
static bool g_mouse_grabbed = false;
static bool g_fullscreen_pending = false;
static unsigned g_windowedSizeAfterLeaveW = 0, g_windowedSizeAfterLeaveH = 0;   // an options pick made while fullscreen: SDL drops a size set then
static bool g_bootFullscreen = false;   // the window was created fullscreen: its state is verified once, after it is shown
static bool g_show_deferred = false;   // a player boot keeps its window hidden until the first image is ready (show_window)
static SDL_ThreadID g_window_thread = 0;

// GPU-VENDOR-DETECT-1: -1 = not yet probed, 0 = not NVIDIA, 1 = NVIDIA.
// Set once in init_render_context after the GL context is live. Read via
// gos_IsNvidiaGPU() from mclib (bdactor.cpp) to pick vendor-aware defaults.


namespace graphics {

SDL_Window* getSDLWindow() noexcept { return g_sdl_window; }

// Only the video-driver banner is still printed; the render and mode dumps it once also gated are gone.
static bool s_bannerEnabled = true;

// What a RenderWindowHandle points at: the SDL window plus the logical canvas size last requested for it.
struct RenderWindow {
    SDL_Window* sdl = nullptr;
    int canvasW = 0;
    int canvasH = 0;
};

static SDL_Window* sdl_of(RenderWindowHandle handle)
{
    assert(handle);
    return handle->sdl;
}

// Logs the current SDL error under a caller label; returns false so a failing path can return it directly.
static bool report_sdl_failure(std::string_view label)
{
    MC2_LOG(Render, Error, "{}: {}", label, mc2::fmt::safe(SDL_GetError()));
    return false;
}

static void apply_mouse_grab(SDL_Window* window, bool grabbed)
{
    // CURSOR-GRAB-FIX-1 -- THE CHOKEPOINT.
    //
    // Every path that can arm the grab funnels through here:
    //   SDL_EVENT_WINDOW_FOCUS_GAINED -> set_mouse_grab(true)    [gameosmain]
    //   SDL_EVENT_WINDOW_MOVED / RESIZED / SIZE_CHANGED -> refresh_mouse_grab()
    //   resize_window() / set_window_fullscreen() -> refresh_mouse_grab()
    // so guarding HERE closes all of them at once and, critically, keeps them
    // closed: the guard is re-evaluated on every single call, which is what the
    // FOCUS_GAINED re-arm defeats in any startup-only fix. The state variable
    // g_mouse_grabbed records the engine's INTENT, never the decision -- so if a
    // window legitimately becomes visible again, the next refresh re-applies.
    //
    // SMOKE-NO-CURSOR-STEAL-1 gated only on gos_CursorControlSuppressed(), which
    // an MC2_WINDOW_OFFSCREEN run does not set. The result was a shown window at
    // (-32000,-32000) with the user's physical cursor clipped to it. Forcing the
    // RELEASED state (rather than returning early) is deliberate: it also undoes
    // a clip that a previous, unguarded build left behind.
    const char* forbidReason = nullptr;
    if (grabbed && gos_CursorCaptureForbidden(window, &forbidReason)) {
        static const char* s_lastReason = nullptr;
        if (forbidReason != s_lastReason) {
            s_lastReason = forbidReason;
            mc2::fmt::print_out("[CURSOR_GUARD] mouse grab REFUSED ({})\n",
                   forbidReason ? forbidReason : "?");
            fflush(stdout);
        }
        grabbed = false;
    }

    mc2::platform::SetWindowGrab(window, grabbed);
}

void set_mouse_grab(bool grabbed)
{
    g_mouse_grabbed = grabbed;
    apply_mouse_grab(g_sdl_window, grabbed);
}

static SDL_Cursor* s_nativeCursor = nullptr;
static bool s_cursorVisible = false;

// One owner for shape and visibility, including focus regain and software fallback.
void apply_os_cursor_policy(std::string_view why, bool focused)
{
    if (gos_UnattendedRunRequested() || !g_sdl_window) {
        return;
    }
    focused = focused && mc2::platform::WindowOwnsForeground(g_sdl_window);
    const bool forceArrow = mc2::gate::get<"MC2_OS_CURSOR">();
    SDL_SetCursor(focused && s_nativeCursor && !forceArrow ? s_nativeCursor : SDL_GetDefaultCursor());
    const bool hide = focused && !forceArrow && (!s_nativeCursor || !s_cursorVisible);
    mc2::platform::ShowCursor(!hide);
    if (!mc2_diag::tagRequested("CURSOR")) return;
    MC2_LOG(Ui, Info, "[CURSOR] os_cursor event={} focused={:d} visible={:d} os_cursor_gate={:d}",
        mc2::fmt::safe(std::string(why).c_str()), mc2::fmt::as_i32(focused ? 1 : 0),
        mc2::fmt::as_i32(SDL_CursorVisible() ? 1 : 0),
        mc2::fmt::as_i32(mc2::gate::get<"MC2_OS_CURSOR">() ? 1 : 0));
}

void set_native_cursor(SDL_Cursor* cursor, bool visible)
{
    if (s_nativeCursor == cursor && s_cursorVisible == visible) return;
    s_nativeCursor = cursor;
    s_cursorVisible = visible;
    apply_os_cursor_policy("shape", g_sdl_window && (SDL_GetWindowFlags(g_sdl_window) & SDL_WINDOW_INPUT_FOCUS));
}

static LoadingPumpStats s_loadPumps;
// The hang watchdog's load clock: a load keeps the frame counter still on purpose. Only load checkpoints stamp it, never the
// pumped waits on a worker or the GPU, so a wait that never ends still reaches the hang dump.
static std::atomic<Uint64> s_lastLoadPumpMs{0};

void loading_work(const std::function<void()>& work)
{
    if (SDL_GetCurrentThreadID() != g_window_thread || s_loadPumps.phase.empty()) {
        work();
        return;
    }
    mc2vk::present_thread::detail::workPumping(work, loading_live_tick);
}

static void verify_boot_fullscreen(SDL_Window* win);   // below: judges a fullscreen start once the window is shown

void show_window(RenderWindowHandle rw_handle)
{
    if (!g_show_deferred) return;
    g_show_deferred = false;
    if (auto* rw = static_cast<RenderWindow*>(rw_handle)) {
        SDL_ShowWindow(rw->sdl);
        verify_boot_fullscreen(rw->sdl);   // only now is the fullscreen size real; before it the drawable is the creation size
    }
}

static LoadPresentStats s_loadPresents;
void note_loading_present()
{
    const Uint64 now = SDL_GetTicks();
    const Uint64 gap = s_loadPresents.last ? now - s_loadPresents.last : 0;
    if (gap >= 1000 && mc2_diag::tagRequested("LOAD_GAP"))   // what the screen was blocked on: the longest own-time load scope that ended inside the gap
        mc2::fmt::print_out("[LOAD_GAP v1] gap_ms={} phase={} longest_scope={} scope_ms={}\n", gap, s_loadPumps.phase,
            mc2::load::g_gapCulprit.name.empty() ? std::string_view("none") : mc2::load::g_gapCulprit.name, mc2::load::g_gapCulprit.ns / 1000000);
    mc2::load::g_gapCulprit = {};
    mc2::load::g_lastPresentNs = mc2::load::clockNs();
    s_loadPresents.presented(now, s_loadPumps.phase);
}

void loading_live_tick()
{
    if (SDL_GetCurrentThreadID() != g_window_thread || s_loadPumps.phase.empty()) return;
    s_lastLoadPumpMs.store(SDL_GetTicks(), std::memory_order_relaxed);   // the load work is still running
    mc2vk::present_thread::pumpWindowMessages();
    // The wait's own thread keeps the screen alive: redraw_loading_screen caps its rate and refuses to nest inside a frame.
    if (!SmokeMode::state().headless && mc2::gate::get<"MC2_LOADING_LIVE">()) redraw_loading_screen();
}

std::string_view loading_phase() { return s_loadPumps.phase; }

// The scope/file-open checkpoint: events only. A scope can end inside the GPU submit lock (waitIdle's gpuwait scope), where a redraw
// would deadlock on it, so only the explicit pump_loading_events() call sites between steps may redraw.
static void loading_scope_checkpoint()
{
    s_lastLoadPumpMs.store(SDL_GetTicks(), std::memory_order_relaxed);
    pump_window_events();
}

void begin_loading_events()
{
    mc2::load::checkpoint = loading_scope_checkpoint;
    s_loadPumps.begin(SDL_GetTicks());   // a mission load holds the hang dump off through its checkpoints (s_lastLoadPumpMs), not g_openLoads
    s_loadPresents.begin(SDL_GetTicks());
    mc2::load::setStatus(mc2::load::Step::None);
}

void loading_events_phase(std::string_view phase) {
    if (!s_loadPumps.phase.empty()) s_loadPumps.phase = phase;
}

void end_loading_events()
{
    mc2::load::checkpoint = nullptr;
    pump_loading_events();
    mc2::fmt::print_out("[LOAD_PUMP] max_gap_ms={} phase={}\n", s_loadPumps.maxGap,
        s_loadPumps.maxPhase.empty() ? "no_window" : s_loadPumps.maxPhase);
    s_loadPresents.end(SDL_GetTicks());
    mc2::fmt::print_out("[LOAD_PRESENT v1] live={} presents={} max_gap_ms={} phase={}\n", mc2::gate::get<"MC2_LOADING_LIVE">() ? 1 : 0,
        s_loadPresents.count, s_loadPresents.maxGap, s_loadPresents.maxPhase.empty() ? "none" : s_loadPresents.maxPhase);
    mc2::load::setStatus(mc2::load::Step::None);
    s_loadPumps.phase = {};
}

void pump_loading_events()
{
    s_lastLoadPumpMs.store(SDL_GetTicks(), std::memory_order_relaxed);
    pump_window_events();
    // Every load checkpoint (each load scope's end and the explicit pumps between steps) also keeps the loading screen presenting; the redraw
    // caps its own rate, so a dense run of checkpoints costs nothing.
    if (SDL_GetCurrentThreadID() == g_window_thread && !s_loadPumps.phase.empty() && !SmokeMode::state().headless && mc2::gate::get<"MC2_LOADING_LIVE">())
        redraw_loading_screen();
}

void pump_window_events()
{
    auto& meter = mc2::loadpump::meter;
    if (SmokeMode::state().headless) {
        meter.service(SDL_GetTicks(), true);
        return;
    }
    if (!g_sdl_window || SDL_GetCurrentThreadID() != g_window_thread) return;
    if (!meter.due(SDL_GetTicks())) return;
    const Uint64 stamp = SDL_GetTicks();
    if (!s_loadPumps.phase.empty() && stamp - s_loadPumps.lastPump >= 250)
        mc2::fmt::print_out("[LOAD_PUMP] gap_ms={} phase={}\n",
            stamp - s_loadPumps.lastPump, s_loadPumps.phase);
    s_loadPumps.pumped(stamp);
    // Pump only: do not consume quit/focus/input events or reenter the game mid-load.
    SDL_PumpEvents();
    note_real_pump();
    meter.service(SDL_GetTicks(), false);
}

// unfocused-not-responding breadcrumb: a window thread that pumps nothing for 4 s is about to be ghosted ("not responding"), and a
// ghost the user or Windows closes leaves no dump and no EXIT_REASON. A watchdog writes MAIN_STALL begin/end to the diagnostic trace.
static std::atomic<Uint64> s_lastWindowPumpMs{0};
static std::atomic<Uint64> s_lastRealPumpMs{0};   // only SDL_PumpEvents/SDL_PollEvent: what Windows' hung verdict actually sees
void note_window_pumped() { s_lastWindowPumpMs.store(SDL_GetTicks(), std::memory_order_relaxed); }
#ifdef PLATFORM_WINDOWS
static std::atomic<void*> s_watchHwnd{nullptr};   // set on the window thread: native handle lookup stays on the window thread
#endif
// WINDOW_REQ v2 (v1 + grab_skipped, focus_gained, focus_lost): per-kind window requests issued by the game, one line per 5 s, only when MC2_DIAG_TAGS asks for WINDOW_REQ.
static void trace_window_requests(Uint64 now)
{
    static const bool on = mc2_diag::tagRequested("WINDOW_REQ");
    static Uint64 next = 0;
    if (!on || now < next) return;
    next = now + 5000;
    const auto c = mc2::platform::WindowRequestSnapshot();
    MC2_LOG(Render, Info, "[WINDOW_REQ] v2 fullscreen={} size={} position={} grab={} grab_skipped={} focus_gained={} focus_lost={}",
        mc2::fmt::as_i32(static_cast<int>(c.fullscreen)), mc2::fmt::as_i32(static_cast<int>(c.size)), mc2::fmt::as_i32(static_cast<int>(c.position)),
        mc2::fmt::as_i32(static_cast<int>(c.grab)), mc2::fmt::as_i32(static_cast<int>(c.grabSkipped)),
        mc2::fmt::as_i32(static_cast<int>(c.focusGained)), mc2::fmt::as_i32(static_cast<int>(c.focusLost)));
}
void note_real_pump() {
#ifdef PLATFORM_WINDOWS
    if (!s_watchHwnd.load(std::memory_order_relaxed) && g_sdl_window) {
        s_watchHwnd.store(mc2::platform::NativeWindowHandle(g_sdl_window), std::memory_order_relaxed);
    }
#endif
    const Uint64 now = SDL_GetTicks();
    s_lastRealPumpMs.store(now, std::memory_order_relaxed);
    s_lastWindowPumpMs.store(now, std::memory_order_relaxed);
    trace_window_requests(now);
}
// HUNG v1: Windows' own "not responding" verdict on our window, sampled every watchdog tick; MAIN_STALL kind=watchdog_late when the
// watchdog itself ran late (a process-wide freeze, e.g. paging). Rows only, never a dump.
static void sample_hung(mc2::hung::Watch& hw, uint32_t frame)
{
#ifdef PLATFORM_WINDOWS
    void* const hwnd = s_watchHwnd.load(std::memory_order_relaxed);
    const uint64_t pf = mc2::platform::QueryProcessMemory().pageFaults;
    const Uint64 now = SDL_GetTicks();
    const auto edge = hw.step(now, mc2::platform::WindowHung(hwnd), pf);
    if (edge == mc2::hung::Edge::None && !hw.lateRow()) return;
    const bool loading = g_openLoads.load(std::memory_order_relaxed) > 0;
    const bool trace = mc2_diag::enabled();   // stdout gets the same row (harness logs; the trace may be off)
    const Uint64 stamp = s_lastWindowPumpMs.load(std::memory_order_relaxed), real = s_lastRealPumpMs.load(std::memory_order_relaxed);
    const char* phase = current_main_phase();
    char data[320];
    if (edge != mc2::hung::Edge::None) {
        // owner_tid: the thread Windows judges; window_tid: the thread that created the SDL window and runs process_events.
        const auto ownerTid = mc2::platform::WindowThread(hwnd);
        mc2::fmt::to_buf(data, "{{\"event\":\"{}\",\"ms\":{},\"hung_ms\":{},\"phase\":\"{}\",\"stamp_gap_ms\":{},\"real_pump_gap_ms\":{},\"pf_delta\":{},\"watchdog_late_ms\":{},\"owner_tid\":{},\"window_tid\":{}}}",
            edge == mc2::hung::Edge::Begin ? "begin" : "end", now, hw.hungMs, phase, stamp ? now - stamp : 0, real ? now - real : 0, hw.pfDelta, hw.lateMs,
            static_cast<unsigned long>(ownerTid), static_cast<unsigned long>(g_window_thread));
        mc2::fmt::print_out("[HUNG v1] frame={} {}\n", frame, data);
        if (trace) mc2_diag::writeEvent("HUNG", 1, frame, data);
    }
    if (hw.lateRow()) {
        mc2::fmt::to_buf(data, "{{\"event\":\"watchdog_late\",\"watchdog_late_ms\":{},\"phase\":\"{}\",\"real_pump_gap_ms\":{}}}",
            hw.lateMs, phase, real ? now - real : 0);
        mc2::fmt::print_out("[{}] frame={} {}\n", loading ? "SLOW_LOAD" : "MAIN_STALL", frame, data);
        if (trace) mc2_diag::writeEvent(loading ? "SLOW_LOAD" : "MAIN_STALL", 1, frame, data);
    }
    fflush(stdout);
    if (trace) mc2_diag::flush();
#else
    (void)hw; (void)frame;
#endif
}

static void start_main_stall_watchdog()
{
    std::thread([] {
        mc2::loadpump::StallWatch watch;
        mc2::hung::Watch hungWatch;
        mc2::hung::HangClock hang{0, SDL_GetTicks()};
        mc2::hung::LoadHold loadHold;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(mc2::hung::Watch::kPeriodMs));
            sample_hung(hungWatch, g_mc2FrameCounter.load(std::memory_order_relaxed));
            // Hang dump (see HangClock): the window pump stamp is no use here, main's pumped waits refresh it while the frame is stuck.
            const uint32_t frame = g_mc2FrameCounter.load(std::memory_order_relaxed);
            const bool loading = g_openLoads.load(std::memory_order_relaxed) > 0;
            const Uint64 loadMs = loadHold.stamp(SDL_GetTicks(), g_openLoads.load(std::memory_order_relaxed) > 0 ? (std::max)(g_loadScopeSerial.load(std::memory_order_relaxed), 1u) : 0u, s_lastLoadPumpMs.load(std::memory_order_relaxed));
            if (hang.step(SDL_GetTicks(), frame, loadMs))
                crashbundle_hang_dump(loading ? "mission load made no progress for 60 s" : "frame counter stalled > 12 s outside loading");
            const Uint64 last = s_lastWindowPumpMs.load(std::memory_order_relaxed);
            const auto edge = watch.step(last ? SDL_GetTicks() - last : 0, loading ? 2001 : 4000);
            if (edge == mc2::loadpump::StallEdge::None) continue;
            char data[160];
            mc2::fmt::to_buf(data, "{{\"event\":\"{}\",\"gap_ms\":{},\"phase\":\"{}\"}}", edge == mc2::loadpump::StallEdge::Begin ? "begin" : "end",
                             watch.gap, current_main_phase());
            mc2::fmt::print_out("[{}] frame={} {}\n", loading ? "SLOW_LOAD" : "MAIN_STALL", frame, data);
            fflush(stdout);
            if (!mc2_diag::enabled()) continue;
            mc2_diag::writeEvent(loading ? "SLOW_LOAD" : "MAIN_STALL", 1, frame, data);
            mc2_diag::flush();
        }
    }).detach();
}

void begin_variant_load()
{
    mc2::loadpump::meter.variants.begin(SDL_GetTicks(), "initVariants.catalog", SmokeMode::state().headless);
    pump_loading_events();
}

void end_variant_load()
{
    auto& scope = mc2::loadpump::meter.variants;
    scope.end(SDL_GetTicks());
    if (mc2_diag::tagRequested("LOAD_PUMP"))
        MC2_LOG(Io, Info, "[LOAD_PUMP v1] max_gap_ms={} phase={} scope=initVariants mode={} services={}",
            scope.maxGap, scope.worst, scope.attempted ? "attempted-pump" : "actual-service", scope.services);
}

void refresh_mouse_grab()
{
    apply_mouse_grab(g_sdl_window, g_mouse_grabbed);
}

// NOFOCUS-HARDEN-1 -- correct-at-creation offscreen geometry.
//
// WHY: an agent-launched engine window must never occupy visible desktop area
// at ANY point in its lifetime. The previous design created the window at
// options.cfg size in the middle of the desktop and relied on an EXTERNAL
// python poller (smoke_lib/nofocus.park_window_offscreen, 250ms tick) to move
// it away afterwards. That guarantees a multi-second desktop-covering flash on
// every single launch -- measured live at 1719x995 on a 1707x960 desktop --
// which is precisely the user-visible complaint. Post-hoc repositioning is the
// wrong shape: the only way for the window to never be seen is for it to never
// be created anywhere visible.
//
// MC2_WINDOW_OFFSCREEN=1 makes the position right at CreateWindow time:
//   * the SDL window is created HIDDEN at (-32000,-32000) -- so even the
//     CreateWindowEx call never places an HWND on a visible pixel;
//   * the position is re-asserted immediately before the single SDL_ShowWindow;
//   * fullscreen is refused outright (a fullscreen window has no position to
//     move and would cover the display regardless);
//   * enforce_window_offscreen() re-asserts it SYNCHRONOUSLY after every later
//     mode change (resize_window / set_window_fullscreen -- which is how
//     prefs.applyPrefs()'s SetScreenMode re-issue used to bounce the window
//     back to centre mid-boot).
//
// -32000 is off every physical monitor on a normal multi-mon layout and is
// what Windows itself uses for minimized-window placeholders. The GL drawable
// keeps its full size, so glReadPixels/FBO readback captures (the golden
// visual-capture path) are completely unaffected -- unlike minimizing, which
// makes SDL throttle and can zero the drawable.
static const int kOffscreenWindowX = -32000;
static const int kOffscreenWindowY = -32000;

bool window_offscreen_requested()
{
    // CURSOR-GRAB-FIX-1: delegates to the one parse of MC2_WINDOW_OFFSCREEN
    // (gameos_input.cpp), which the cursor-capture policy also reads. Two
    // independent parses of the same variable is how "offscreen" and "may not
    // take the cursor" drifted apart in the first place -- the window went off
    // the desktop and the pointer went with it.
    return gos_WindowOffscreenRequested();
}

static void apply_offscreen_position(SDL_Window* w)
{
    if (!w || !window_offscreen_requested())
        return;
    mc2::platform::NoteWindowRequest(mc2::platform::WindowRequest::Position);
    SDL_SetWindowPosition(w, kOffscreenWindowX, kOffscreenWindowY);
}

// CURSOR-GRAB-FIX-1 (adversarial pass): the two ways an unattended window could
// still take input AFTER the grab chokepoint was closed.
//
//   1. WS_EX_NOACTIVATE. SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN governs only
//      the ShowWindow at creation. It does nothing about LATER activation --
//      the offscreen window still carried a taskbar button and an Alt-Tab
//      entry, so one Alt-Tab and the user's KEYSTROKES went into the engine.
//      WS_EX_NOACTIVATE makes the window refuse activation for its whole life
//      and, per MSDN, keeps it off the taskbar. The window still receives and
//      paints messages, which is all an offscreen render source needs.
//
//   2. SDL_HINT_MOUSE_AUTO_CAPTURE (default ON) makes SDL call Win32
//      SetCapture() while a mouse button is held over the window -- a capture
//      path that never consults our grab state. Unreachable in practice for a
//      window at (-32000,-32000) because the user cannot click on it, but
//      "unreachable in practice" is exactly the reasoning that shipped the bug
//      being fixed here, so it is turned off explicitly instead.
//
// Applied ONLY when the run already declared itself unattended, so a normal
// interactive launch is byte-identical to before.
//
// META4-CLOSE-1: gated on gos_NoUserPresentRequested(), NOT
// gos_UnattendedRunRequested(). The union included a bare MC2_NO_CURSOR_GRAB=1,
// which is a documented user-facing INTERACTIVE option, so a player who set it
// to play without a cursor clamp got a window with no taskbar button, no
// Alt-Tab entry and no way to give it keyboard focus. Both styles here are
// about putting the window out of the user's REACH, which is only ever right
// when there is no user watching it.
static void apply_unattended_window_styles(SDL_Window* window)
{
    if (!window || !gos_NoUserPresentRequested())
        return;

    SDL_SetHint(SDL_HINT_MOUSE_AUTO_CAPTURE, "0");

    mc2::platform::SetWindowUnattended(window);
}

void enforce_window_offscreen(RenderWindowHandle rw_handle)
{
    if (!window_offscreen_requested())
        return;
    RenderWindow* rw = static_cast<RenderWindow*>(rw_handle);
    if (rw)
        apply_offscreen_position(rw->sdl);
}

void window_checkpoint(std::string_view why, bool restore)
{
    if (!g_sdl_window) return;
    const auto r = mc2::platform::GetWindowDisplayRect(g_sdl_window);
    const auto window = mc2::platform::WindowBounds(g_sdl_window);
    if (restore && !window_offscreen_requested() && r.w > 0 && r.h > 0 &&
        (SDL_GetWindowFlags(g_sdl_window) & SDL_WINDOW_FULLSCREEN) &&
        (window.x != r.x || window.y != r.y || window.w != r.w || window.h != r.h))
        mc2::platform::RepairFullscreenRect(g_sdl_window);
    if (!mc2::gate::get<"MC2_RES_DIAG">()) return;
    int dw = 0, dh = 0;
    SDL_GetWindowSizeInPixels(g_sdl_window, &dw, &dh);
    mc2::fmt::print_out("[RES_DIAG] checkpoint={} flags={} window={},{},{},{} monitor={},{},{},{} drawable={}x{}\n",
        why, SDL_GetWindowFlags(g_sdl_window), window.x, window.y, window.w, window.h, r.x, r.y, r.w, r.h, dw, dh);
#ifdef MC2_VULKAN
    // Extents are stable after the worker seals, until main queues the next frame.
    mc2vk::present_thread::waitSealed();
    const auto& health = mc2vk::getOrCreateEnginePresentVk().health();
    mc2::fmt::print_out("[RES_DIAG] checkpoint={} swapchain={}x{}\n", why, health.extent_w, health.extent_h);
#endif
}

void set_verbose(bool enabled) {
    s_bannerEnabled = enabled;
}

// Lists the compiled-in SDL video drivers on stderr.
static void log_video_drivers() {
    const int count = SDL_GetNumVideoDrivers();
    if (count <= 0) {
        mc2::fmt::print_err("No built-in video drivers\n");
        return;
    }
    std::string line = "Built-in video drivers:";
    for (int k = 0; k < count; ++k)
        line += (k ? ", " : " ") + std::string(SDL_GetVideoDriver(k) ? SDL_GetVideoDriver(k) : "?");
    mc2::fmt::print_err("{}\n", line);
}

// Window creation flags for this launch (resizable, offscreen-hidden, player-boot fullscreen). Also decides whether the show is deferred.
static SDL_WindowFlags choose_window_flags(bool windowedHint, bool offscreen, bool* deferShow)
{
    SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    // FREE-RESIZE-1: every size consumer re-derives from the drawable each frame, so a windowed window is user-resizable.
    // ISSUE-49 residual: options.cfg FullScreen=FALSE (windowedHint) counts as windowed too.
    if (mc2::gate::get<"MC2_WINDOWED">() || windowedHint)
        flags |= SDL_WINDOW_RESIZABLE;
    if (offscreen) {
        // NOFOCUS-HARDEN-1: created hidden, and never fullscreen (a fullscreen window has no position to hide it at).
        flags |= SDL_WINDOW_HIDDEN;
        flags &= ~static_cast<SDL_WindowFlags>(SDL_WINDOW_FULLSCREEN);
    }
    // A player's full-screen boot is created full screen: a windowed border box that later flips to full screen (when the
    // first frame replays options.cfg) is a visible flash. Unattended and offscreen runs keep the deferred mode change.
    const bool player = !offscreen && !gos_UnattendedRunRequested() && !gos_NoUserPresentRequested();
    if (player && !windowedHint)
        flags |= SDL_WINDOW_FULLSCREEN;
    *deferShow = player;
    return flags;
}

#ifndef PLATFORM_WINDOWS
// Windows takes the icon from mc2.exe's resource (res/mc2.rc.in); the Linux tarball ships icons/mc2.png beside the binary.
static void apply_window_icon(SDL_Window* window)
{
    const char* base = SDL_GetBasePath();
    Image icon;
    if (!icon.loadPNG((std::string(base ? base : "") + "icons/mc2.png").c_str()) || icon.getFormat() != FORMAT_RGBA8)
        return;
    if (SDL_Surface* surface = SDL_CreateSurfaceFrom(icon.getWidth(), icon.getHeight(), SDL_PIXELFORMAT_RGBA32, icon.getPixels(), icon.getWidth() * 4)) {
        SDL_SetWindowIcon(window, surface);   // SDL copies the pixels
        SDL_DestroySurface(surface);
    }
}
#endif

static void apply_saved_fullscreen_mode_at_creation(SDL_Window* win);   // below: the saved size as the exclusive mode

RenderWindow* create_window(const char* title, int width, int height, bool windowed_hint)
{
    // DPI awareness is declared first thing in main() (gameosmain.cpp), before the swapchain probe's hidden window locks the
    // per-process DPI context; MC2_DPI_UNAWARE=1 restores the legacy behaviour.
    // Alt-tab must retain the desktop-sized surface without staying above other apps.
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    SDL_SetHint(SDL_HINT_WINDOW_ALLOW_TOPMOST, "0");

    if (s_bannerEnabled)
        log_video_drivers();

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        mc2::fmt::print_err("Couldn't initialize video driver: {}\n", mc2::fmt::safe(SDL_GetError()));
        return nullptr;
    }
    if (s_bannerEnabled) {
        mc2::fmt::print_err("Video driver: {}\n", mc2::fmt::safe(SDL_GetCurrentVideoDriver()));
        mc2::fmt::print_out("SDL revision: {}\n", mc2::fmt::safe(SDL_GetRevision()));
        mc2::fmt::print_err("SDL version {}\n", SDL_GetVersion());
    }

    // A player launch is activated like any application; only an unattended run is shown without taking the foreground.
    SDL_SetHintWithPriority(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN,
        (gos_UnattendedRunRequested() || gos_NoUserPresentRequested()) ? "0" : "1", SDL_HINT_OVERRIDE);

    // NOFOCUS-HARDEN-1: geometry correct AT CREATION. Hidden plus an explicit offscreen origin means the HWND is never
    // mapped to a visible pixel, not even between CreateWindowEx and the SDL_ShowWindow below.
    const bool offscreen = window_offscreen_requested();
    int originX = mc2::displaypick::g_chosenDisplayId ? SDL_WINDOWPOS_CENTERED_DISPLAY(mc2::displaypick::g_chosenDisplayId) : SDL_WINDOWPOS_CENTERED;
    int originY = originX;
    if (offscreen) {
        originX = kOffscreenWindowX;
        originY = kOffscreenWindowY;
    }
    bool deferShow = false;
    const SDL_WindowFlags flags = choose_window_flags(windowed_hint, offscreen, &deferShow);
    g_show_deferred = deferShow;

    SDL_Window* sdlWin = SDL_CreateWindow(title ? title : "--", width, height, flags | SDL_WINDOW_HIDDEN);
    if (!sdlWin) {
        mc2::fmt::print_err("Couldn't create window: {}\n", mc2::fmt::safe(SDL_GetError()));
        return nullptr;
    }
    mc2::platform::NoteWindowRequest(mc2::platform::WindowRequest::Position);
    SDL_SetWindowPosition(sdlWin, originX, originY);
#ifndef PLATFORM_WINDOWS
    apply_window_icon(sdlWin);
#endif

    // ISSUE-49 verification line (MC2_RES_DIAG): whether the OS window carries the resizable flag.
    if (mc2::gate::get<"MC2_RES_DIAG">()) {
        mc2::fmt::print_out("[RES_DIAG] window flags: resizable={} windowed_env={} windowed_hint={}\n",
            (SDL_GetWindowFlags(sdlWin) & SDL_WINDOW_RESIZABLE) ? 1 : 0,
            mc2::gate::get<"MC2_WINDOWED">() ? 1 : 0, windowed_hint ? 1 : 0);
        fflush(stdout);
    }

    SDL_GetWindowSize(sdlWin, &width, &height);

    // FULLSCREEN-RES: the saved pick (options.cfg, one rule in early_cfg.h; 0,0 = desktop size) is the exclusive mode of a fullscreen boot and of every
    // later entry. It is not the size SDL gave the window: a window created fullscreen reports the desktop size on Linux and macOS. A windowed start
    // sets no mode and reads no mode list. A refused or unoffered mode leaves the desktop mode; the result is verified once the window is shown.
    set_saved_fullscreen_size(static_cast<unsigned>(mc2::earlycfg::g_startupSavedW), static_cast<unsigned>(mc2::earlycfg::g_startupSavedH));
    g_bootFullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
    if (g_bootFullscreen) apply_saved_fullscreen_mode_at_creation(sdlWin);

    // NOFOCUS-HARDEN-1: SDL_SetWindowFullscreenMode can move the window; re-assert the origin right before the only
    // ShowWindow so the first mapped frame is already off the visible desktop.
    apply_offscreen_position(sdlWin);
    // CURSOR-GRAB-FIX-1: non-activating styles go on BEFORE the window is ever mapped, so an unattended window can never
    // be Alt-Tabbed to and take the user's keystrokes.
    apply_unattended_window_styles(sdlWin);
    if (!g_show_deferred) { SDL_ShowWindow(sdlWin); verify_boot_fullscreen(sdlWin); }
    apply_offscreen_position(sdlWin);
    if (offscreen && mc2::gate::get<"MC2_RES_DIAG">()) {
        int px = 0, py = 0;
        SDL_GetWindowPosition(sdlWin, &px, &py);
        mc2::fmt::print_out("[RES_DIAG] offscreen window origin={},{} size={}x{}\n", px, py, width, height);
        fflush(stdout);
    }

    RenderWindow* created = new RenderWindow{sdlWin, width, height};
    g_sdl_window = sdlWin;
    g_window_thread = SDL_GetCurrentThreadID();
    note_window_pumped();
    static const bool watchdogStarted = (start_main_stall_watchdog(), true);
    (void)watchdogStarted;
    return created;
}

// FULLSCREEN-RES: the saved resolution (options.cfg) is the physical size every fullscreen entry applies as its exclusive mode.
static std::atomic<unsigned> g_savedFsW{0}, g_savedFsH{0};
static mc2::present::StartupFailure g_startupFailure;   // creation runs before preferences and the hook exist
static std::atomic<void (*)(unsigned, unsigned, unsigned, unsigned)> g_modeFailureHook{nullptr};

void set_saved_fullscreen_size(unsigned w, unsigned h) { g_savedFsW = w; g_savedFsH = h; }
void set_mode_failure_hook(void (*hook)(unsigned, unsigned, unsigned, unsigned))
{
    g_modeFailureHook = hook;
    // A creation-time refusal predates the hook and preferences: deliver it now that the owner of the saved setting exists.
    if (hook) g_startupFailure.deliver(hook);
}

void report_mode_failure(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH)
{
    if (auto* hook = g_modeFailureHook.load()) hook(refusedW, refusedH, drawW, drawH);
}

// The SDL window behind the transition templates (fullscreen_transition.h).
namespace {
struct SdlFsOps {
    SDL_Window* win;
    SDL_DisplayID forcedDisplay = 0;   // creation: a hidden window can report the primary display (Wayland), so the chosen monitor is named
    SDL_DisplayID display() const { return forcedDisplay ? forcedDisplay : SDL_GetDisplayForWindow(win); }
    bool desktopSize(unsigned* w, unsigned* h) {
        const SDL_DisplayMode* desk = SDL_GetDesktopDisplayMode(display());
        if (!desk) return false;
        *w = static_cast<unsigned>(desk->w); *h = static_cast<unsigned>(desk->h);
        density_ = desk->pixel_density;
        refresh_ = desk->refresh_rate;
        return true;
    }
    float pixelDensity() { return density_; }
    bool exactMode(unsigned w, unsigned h) {
        SDL_DisplayMode m{};
        return SDL_GetClosestFullscreenDisplayMode(display(), static_cast<int>(w), static_cast<int>(h), refresh_, false, &m)
               && m.w == static_cast<int>(w) && m.h == static_cast<int>(h);
    }
    std::optional<mc2::present::FsMode> getMode() {
        const SDL_DisplayMode* m = SDL_GetWindowFullscreenMode(win);
        if (!m) return std::nullopt;
        prev_ = *m;
        return mc2::present::FsMode{static_cast<unsigned>(m->w), static_cast<unsigned>(m->h)};
    }
    bool setMode(const mc2::present::FsMode* m) {
        if (!m) return SDL_SetWindowFullscreenMode(win, nullptr);
        SDL_DisplayMode mode{};
        // The desktop's own refresh rate: the driver takes it with the smaller size, where "any rate" can pick one the link cannot carry.
        if (!SDL_GetClosestFullscreenDisplayMode(display(), static_cast<int>(m->w), static_cast<int>(m->h), refresh_, false, &mode)) return false;
        // Restoring the mode getMode() returned keeps its refresh rate and format, but only on the display the window is on now.
        if (mc2::present::reuseKeptMode(static_cast<uint32_t>(prev_.w), static_cast<uint32_t>(prev_.h), static_cast<uint32_t>(prev_.displayID),
                                        m->w, m->h, static_cast<uint32_t>(display())))
            mode = prev_;
        return SDL_SetWindowFullscreenMode(win, &mode);
    }
    bool setFullscreen(bool on) {
        if (mc2::platform::SetWindowFullscreen(win, on)) return true;
        report_sdl_failure("SDL_SetWindowFullscreen");
        return false;
    }
    bool isFullscreen() { return (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0; }
    void drawable(unsigned* w, unsigned* h) {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(win, &pw, &ph);
        *w = static_cast<unsigned>(pw); *h = static_cast<unsigned>(ph);
    }
    void sync() { SDL_SyncWindow(win); }
    SDL_DisplayMode prev_{};
    float density_ = 1.0f;
    float refresh_ = 0.0f;
};

}

// Completion shared by the immediate toggle, the deferred entry and the boot replay: report the failure, reconcile Environment.fullScreen.
static void complete_fullscreen_request(bool wantFullscreen, const mc2::present::FsResult& r)
{
    const mc2::present::FsCompletion c = mc2::present::completeFullscreenRequest(wantFullscreen, r);
    if (c.reconcileEnvironment) Environment.fullScreen = c.fullscreen ? 1 : 0;
    if (c.report) report_mode_failure(g_savedFsW, g_savedFsH, c.drawW, c.drawH);
}

static void log_fullscreen_entry(std::string_view what, const mc2::present::FsResult& r, unsigned savedW, unsigned savedH)
{
    if (mc2_diag::tagRequested("FULLSCREEN_MODE"))
        MC2_LOG(Render, Info, "[FULLSCREEN_MODE v1] {} saved={}x{} ok={} fullscreen={} drawable={}x{}{}", what, savedW, savedH,
            r.ok ? 1 : 0, r.fullscreen ? 1 : 0, r.drawW, r.drawH, r.ok ? std::string() : std::string(" error=") + mc2::fmt::safe(SDL_GetError()) + " before_fallback=" +
            std::to_string(r.beforeW) + "x" + std::to_string(r.beforeH) + (r.beforeFullscreen ? "/fullscreen" : "/windowed"));
}

// Applies the saved size as the exclusive mode when the window is created fullscreen. SDL keeps it (and the fullscreen flag) pending until the
// window is shown; verify_boot_fullscreen judges the result then.
static mc2::present::FsApply g_bootApply;
static void apply_saved_fullscreen_mode_at_creation(SDL_Window* win)
{
    SdlFsOps ops{win};
    ops.forcedDisplay = static_cast<SDL_DisplayID>(mc2::displaypick::g_chosenDisplayId);
    g_bootApply = mc2::present::applyAtCreation(ops, true, g_savedFsW, g_savedFsH);
}

// After SDL_ShowWindow: the size and state the window really has. A refused exclusive mode falls back once to desktop fullscreen; a failure is held
// for the hook (creation runs before preferences exist) and delivered when it is set.
static void verify_boot_fullscreen(SDL_Window* win)
{
    if (!g_bootFullscreen) return;
    g_bootFullscreen = false;
    SdlFsOps ops{win};
    const unsigned w = g_savedFsW, h = g_savedFsH;
    const mc2::present::FsResult r = mc2::present::verifyBootFullscreen(ops, g_bootApply, w, h, g_startupFailure);
    log_fullscreen_entry("boot", r, w, h);
    if (!r.ok) {
        MC2_LOG(Render, Warn, "[FULLSCREEN_MODE v1] boot asked={}x{} real={}x{} fullscreen={} before_fallback={}x{}{} plan={} mode_set={}: the saved size is not what the display shows", w, h, r.drawW, r.drawH,
            r.fullscreen ? 1 : 0, r.beforeW, r.beforeH, r.beforeFullscreen ? "/fullscreen" : "/windowed",
            static_cast<int>(g_bootApply.plan), g_bootApply.setReturned ? 1 : 0);
        if (auto* hook = g_modeFailureHook.load()) g_startupFailure.deliver(hook);
    }
}

// Enter fullscreen at the saved size; one completion path for the failure.
static bool enter_fullscreen(SDL_Window* win)
{
    SdlFsOps ops{win};
    const unsigned w = g_savedFsW, h = g_savedFsH;
    const mc2::present::FsResult r = mc2::present::enterFullscreen(ops, w, h);
    log_fullscreen_entry("entered", r, w, h);
    complete_fullscreen_request(true, r);
    return r.ok;
}

// PERF-09: a fullscreen window changes its display mode for an options apply (fullscreenMode); the drawable then follows and the
// present path rebuilds the swapchain through decideResize. A logical/video canvas change never resizes the fullscreen surface.
// False when the change did not take (verified from the window; the previous mode is restored).
static bool apply_fullscreen_display_mode(SDL_Window* win, mc2::present::PhysResizeAction action, int width, int height)
{
    SdlFsOps ops{win};
    const mc2::present::FsMode want{static_cast<unsigned>(width), static_cast<unsigned>(height)};
    const mc2::present::FsResult r = mc2::present::changeFullscreenMode(ops, action == mc2::present::PhysResizeAction::DesktopMode ? nullptr : &want);
    if (mc2_diag::tagRequested("FULLSCREEN_MODE"))
        MC2_LOG(Render, Info, "[FULLSCREEN_MODE v1] request={}x{} mode={} applied={} drawable={}x{}{}", width, height,
            action == mc2::present::PhysResizeAction::DesktopMode ? "desktop" : "display", r.ok ? 1 : 0, r.drawW, r.drawH,
            r.ok ? std::string() : std::string(" error=") + mc2::fmt::safe(SDL_GetError()));
    return r.ok;
}

bool resize_window(RenderWindowHandle handle, int width, int height, bool fullscreenMode) {
    SDL_Window* const win = sdl_of(handle);

    const bool fullscreen = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
    uint32_t desktopW = 0, desktopH = 0;
    SDL_DisplayMode mode{};
    bool offered = false;
    if (fullscreen && fullscreenMode) {
        const SDL_DisplayID display = SDL_GetDisplayForWindow(win);
        if (const SDL_DisplayMode* desk = SDL_GetDesktopDisplayMode(display)) {
            desktopW = static_cast<uint32_t>(desk->w);
            desktopH = static_cast<uint32_t>(desk->h);
        }
        offered = SDL_GetClosestFullscreenDisplayMode(display, width, height, 0.0f, false, &mode) && mode.w == width && mode.h == height;
    }
    bool applied = true;
    const mc2::present::PhysResizeAction action = mc2::present::planPhysicalResize(fullscreen, fullscreenMode,
        static_cast<uint32_t>(width), static_cast<uint32_t>(height), desktopW, desktopH, offered);
    if (fullscreen && fullscreenMode) {
        g_windowedSizeAfterLeaveW = static_cast<unsigned>(width);
        g_windowedSizeAfterLeaveH = static_cast<unsigned>(height);
    }
    if (action == mc2::present::PhysResizeAction::SetWindowSize) {
        mc2::platform::NoteWindowRequest(mc2::platform::WindowRequest::Size);
        SDL_SetWindowSize(win, width, height);
        g_windowedSizeAfterLeaveW = g_windowedSizeAfterLeaveH = 0;
    } else if (action != mc2::present::PhysResizeAction::Keep) {
        applied = apply_fullscreen_display_mode(win, action, width, height);
    } else if (fullscreenMode) {
        applied = false;   // fullscreen options apply of a size the display does not offer
        if (mc2_diag::tagRequested("FULLSCREEN_MODE"))
            MC2_LOG(Render, Info, "[FULLSCREEN_MODE v1] request={}x{} kept: the display does not offer it", width, height);
    }
    handle->canvasW = width;
    handle->canvasH = height;
    // NOFOCUS-HARDEN-1: SDL re-centres on resize, so re-assert the offscreen origin synchronously (the boot path
    // prefs.applyPrefs() -> gos_SetScreenMode lands here and used to undo a one-shot park).
    apply_offscreen_position(win);
    if (win == g_sdl_window) {
        refresh_mouse_grab();
        apply_os_cursor_policy("window_mode", (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS) != 0);
    }
    return applied;
}

bool set_window_fullscreen(RenderWindowHandle handle, bool wantFullscreen) {
    SDL_Window* const win = sdl_of(handle);

    // NOFOCUS-HARDEN-1: a fullscreen window covers the display and no position hides it, so under MC2_WINDOW_OFFSCREEN
    // the request (options.cfg FullScreen=TRUE replayed by prefs.applyPrefs()) is refused rather than granted and parked.
    if (wantFullscreen && window_offscreen_requested())
        wantFullscreen = false;

    g_fullscreen_pending = should_defer_fullscreen(wantFullscreen, mc2::platform::WindowOwnsForeground(win),
        gos_UnattendedRunRequested() || gos_NoUserPresentRequested());
    if (g_fullscreen_pending)
        return true;

    const bool isFullscreen = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
    bool entered = true;
    if (needs_fullscreen_change(isFullscreen, wantFullscreen)) {
        if (wantFullscreen) entered = enter_fullscreen(win);
        else {
            if (!mc2::platform::SetWindowFullscreen(win, false)) return report_sdl_failure("SDL_SetWindowFullscreen");
            // The picked size reaches a window that comes back from fullscreen (Windowed and 1280x720 picked together).
            if (g_windowedSizeAfterLeaveW && g_windowedSizeAfterLeaveH) {
                mc2::platform::NoteWindowRequest(mc2::platform::WindowRequest::Size);
                SDL_SetWindowSize(win, static_cast<int>(g_windowedSizeAfterLeaveW), static_cast<int>(g_windowedSizeAfterLeaveH));
                g_windowedSizeAfterLeaveW = g_windowedSizeAfterLeaveH = 0;
            }
        }
    }

    // Leaving fullscreen restores the pre-fullscreen (visible) origin; re-assert.
    apply_offscreen_position(win);
    window_checkpoint("mode_after", wantFullscreen);

    if (win == g_sdl_window) {
        refresh_mouse_grab();
        apply_os_cursor_policy("window_mode", (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS) != 0);
    }
    return entered;
}

void apply_pending_fullscreen(SDL_Window* window)
{
    if (!g_fullscreen_pending || !mc2::platform::WindowOwnsForeground(window)) return;
    g_fullscreen_pending = false;
    if (!needs_fullscreen_change((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0, true)) return;
    enter_fullscreen(window);   // deferred entry takes the same saved-size path and failure handling as the immediate toggle
}

// True when the primary display offers exactly width x height in the pixel format the bpp selects.
bool is_mode_supported(int width, int height, int bpp)
{
    const SDL_PixelFormat wanted = bpp == 16 ? SDL_PIXELFORMAT_RGB565 : SDL_PIXELFORMAT_XRGB8888;
    SDL_DisplayMode nearest;
    if (!SDL_GetClosestFullscreenDisplayMode(SDL_GetPrimaryDisplay(), width, height, 0.0f, false, &nearest))
        return report_sdl_failure("resize_window");
    return nearest.w == width && nearest.h == height && nearest.format == wanted;
}

// get_window_display_index / get_num_display_modes / get_display_mode_by_index moved to Platform/WindowInput.cpp (R1-window).
void get_window_size(RenderWindowHandle handle, int* width, int* height) {
    assert(handle && width && height);
    *width = handle->canvasW;
    *height = handle->canvasH;
}

}  // namespace graphics

bool gos_WindowInBackground()
{
    if (!g_sdl_window || gos_NoUserPresentRequested()) return false;
    const bool cloaked = mc2::platform::WindowCloaked(g_sdl_window);
    return gos_BackgroundSkipsPresent(gos_WindowUserVisible(g_sdl_window), cloaked);
}

bool gos_WindowUnfocused()
{
    if (!g_sdl_window || gos_NoUserPresentRequested()) return false;
    return gos_BackgroundPauses(gos_WindowInBackground(), (SDL_GetWindowFlags(g_sdl_window) & SDL_WINDOW_INPUT_FOCUS) != 0);
}

namespace graphics {
bool is_window_fullscreen(RenderWindowHandle handle) {
    return (SDL_GetWindowFlags(sdl_of(handle)) & SDL_WINDOW_FULLSCREEN) != 0;
}

void get_drawable_size(RenderWindowHandle handle, int* width, int* height) {
    assert(handle && width && height);
    SDL_GetWindowSizeInPixels(handle->sdl, width, height);
}

void destroy_window(RenderWindowHandle handle) {
    SDL_Window* const win = handle->sdl;
    if (win == g_sdl_window)
        set_mouse_grab(false);
    mc2::platform::ShowCursor(true);
    SDL_DestroyWindow(win);
    delete handle;

    g_sdl_window = nullptr;
#ifdef PLATFORM_WINDOWS
    s_watchHwnd.store(nullptr, std::memory_order_relaxed);
#endif
}

} // namespace graphics
