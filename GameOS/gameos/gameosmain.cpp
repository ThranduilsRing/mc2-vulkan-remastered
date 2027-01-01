#include "mc2_czstring.h"
#include "mission_warmup.h"
#include "mc2_dialog.h"
#include "Platform/DataPath.hpp"
#include "Platform/Window.hpp"
#include "Platform/Dialog.hpp"
#include "gos_render.h"
#include "../../code/net/runtime.h"
#include "../../code/game_editor.h"
#include "../../code/net/user_paths.h"
#include "../../code/prefs_init.h"
#include "load_scope.h"
#include "load_status.h"
#include "diagnostic_trace.h"
#include "mclib/pak_zip.h"
#include "loading_pump_meter.h"
#include "../../GuiRuntime/PlayerFrontEnd.h"
#include "../../GuiRuntime/GuiRuntime.h"
#include <memory>
#include <atomic>
#include <chrono>
#include <thread>
#include <filesystem>
#if defined(PLATFORM_WINDOWS) && !defined(DISABLE_GAMEOS_MAIN)
#include <cstdlib>
#include <cstring>
#include "../../tools/mc2_updater/apply.h"   // 1570: resumeCommand at the very start of the game
#include "Platform/Process.hpp"
#endif
#include <print>
#include <stdexcept>
#include <string_view>
#include "mc2fmt.h"
#include "Gates/render_options.h"
#include "gameos.hpp"
#include "gameos_debug_keys.h"
#include "hitch_stats.h"
#include "perf_readout.h"
#include "early_cfg.h"
#include "vk_gpu_profile.h"
#include "../../RenderCore/TextureService.h"
#include "mc2_diag_verbose.h"  // QUIET-DEFAULT-BUILD-1
#include "render_host_kind.h"
#include "present_thread.h"
#include "render_frame_driver.h"       // RenderFrameDriver_RenderWorld — Slice 6 shared render seam (gated)
#include "render_snapshot.h"
#include "../../code/tick_commit.h"
#include "../../code/render_view.h"
#include "draw_packet_emitter.h"       // DrawPacket v0
#include "gos_static_prop_batcher.h"   // batcher_getSortedPacketCount — explicit, do not rely on transitive
#include "../../RenderCore/MaterialGpu.h"  // RenderCore::MaterialGpu for g_dpSelProp albedoTex fill
#include "build_identity.h"          // Stable build identity declarations
#include "prop_mesh_cache.h"          // setBuildKey
#include "user_cache_sweep.h"         // sweepUserCache
#include "../../mclib/fast_hash.h"
#include "../../mclib/vfs.h"          // setDigestBuildKey
#include "../../RenderCore/ResolutionContract.h"  // META-FIX design D: MC2_RES_ASSERT audit
#include "vk_shared_gbuffer_gate.h"        // mc2vkgate::umbrellaOn (the VK umbrella adapter)
#include <stdio.h>
#include "Platform/GameStartup.hpp"
#include <stdlib.h>
#include <vector>
#include <unordered_set>
#include <cstring>
#include <ctime>
#include "gameosmain_internal.h"
#include "focus_regain_meter.h"
#include "present_thread.h"
#include "utils/timing_math.h"

#include "Platform/Clock.hpp"
#include "Platform/FileSystem.hpp"
#include <SDL3/SDL.h>
#include "gos_gamepad.h"
#include "gos_joystick.h"

#include "utils/color_utils.h"
#include "gos_postprocess.h"
#include "gos_validate.h"
#include "gos_screenshot.h"   // TGA capture of the Vulkan present readback
#include "player_screenshot.h"   // F12 picture file names
#include "gos_dev_shell.h"    // DEV-SHELL-1: localhost dev command socket (MC2_DEV_SHELL)
#include "gos_visual_capture.h"  // [VISUAL_CAPTURE v1] S9 PNG+sidecar + bookmark replay
#include "gos_static_prop_killswitch.h"
#include "gos_static_prop_registry.h"  // Stage 3.C: isEnabled() for [INSTR v1]
#include "../../RenderWorld/RenderWorld.h"  // M1 Task 14
#include "../../RenderCore/FramePackets.h"
#include "../../mclib/render_contract.h"   // Phase 2 assert init
#include "../../mclib/camera.h"   // CAMERA-PARK-1: extern CameraPtr eye (pose pin fixture)
#include "asset_scale.h"
#include "gos_crashbundle.h"
#include "hung_watch.h"
#include "gos_smoke.h"
#include "gpu_memory_report.h"   // [VRAM v1] load_end / run_end lines and the Tracy VRAM plot

#include <csignal>
#include "gos_profiler.h"
#include "tgl.h"
#include "gos_object_recon_tracy.h"  // [OBJECT_RECON v1] slice-2 recon zero (env-gated)
#include "projectz_trace.h"  // projectz_trace_init/frame_tick/shutdown (PROJECTZ v1)
#include "battle_bench.h"
#include "projectz_overlay.h" // RAlt+P debug overlay (commit 4)
#include "render_backend_select.h"  // VK-P13-SELECTOR-1 / T1: MC2_RENDER_BACKEND
#ifdef MC2_VULKAN
#include "vulkan_context.h"         // VK-P13-SELECTOR-1 / T2: shared engine VK device
#include "vk_gpu_profile.h"          // VK-GPU-ZONES: per-frame Tracy GPU collect / pass timestamps
#include "vk_desc_write_cache.h"     // per-frame descriptor write/skip counter (Tracy plot + [VK_DESC_WRITES v1])
#include "vk_render_pass_timer.h"    // Arm(): the timestamp pool is born before a worker thread brackets a pass
#include "../../code/frame_jobs.h"   // frameJobsEnabled(): MC2_FRAME_JOBS=0 keeps recorded islands on the render thread
#include "../../code/job_system.h"   // the Render-domain pool the recorded islands run on
#include "engine_present_vk.h"      // VK-P13-SELECTOR-1 / T3: GL->VK present intercept
#endif
#include "gos_visual_diff.h"  // Stage 2.E pre-HUD capture + Ctrl+Shift+P record
#include "gos_rdoc_capture.h"  // Tier 5: env-gated in-process RenderDoc capture
#include "gos_terrain_indirect.h"  // [INSTR v1] banner: terrain_indirect{,_parity} fields
#include "gpu_cull_record.h"       // C0-1: GpuActorRecord schema selftest
#include "gpu_cull_readback.h"    // C2: async readback ring buffer selftest
#include "object_admission_predicate.h"  // Track A1: init probe + selftest gate
#include "view_registry.h"
#include "debug_state_dump.h"                     // DEBUG-STATE-DUMP-1
// TerrainPatchStream accessors feed the unconditional RenderSnapshot terrain-
// pass fill (TERRAIN-PASS-PACKET-0) below, so this header must NOT be gated on
// MC2_IMGUI — otherwise a non-IMGUI build fails to compile gameosmain.cpp.
#include "gos_terrain_patch_stream.h"             // TERRAIN-SPINE-0
#ifdef MC2_IMGUI
#include "../../GuiRuntime/GuiRuntime.h"
#include "../../GuiRuntime/EditorInspector.h"     // TERRAIN-SPINE-0
#include "imgui_impl_sdl3.h"
#endif
#include "mc2_hitch_trace.h"
#include "gos_render_pass_timer.h"
#include "gos_frame_pass_stats.h"   // [FRAME_PASS_STATS v1] collector
#include "utils/mc2log.h"   // LOGGING-FACADE-P0: mc2::log::init() before the NUL redirect
#include "Gates/gate_cold.h"   // typed gate registry: main-entered marker, invalidateAll, [CONFIG v1]
#include "mc2fmt.h"
#include "../../mclib/sim_overlap.h"

#ifndef MC2_RELEASE_VERSION
#define MC2_RELEASE_VERSION "0.1"
#endif
static constexpr const char* kReleaseName = "MechCommander 2 Vulkan " MC2_RELEASE_VERSION;   // project(mc2 VERSION) in CMakeLists.txt

// Tier-1 instrumentation (stability spec §5.1): single source of truth for
// the frame=... field used by TGL_POOL, DESTROY, and GL_ERROR log lines.
// Definition lives in mclib/tgl.cpp so data tools (aseconv, pak, makefst,
// makersp) that link mclib without gameosmain still resolve the symbol.
// This TU owns the per-frame increment; everyone else is a read-only extern.

static bool g_exit{};
// The frame counter stands still for good once the loop is over and the teardown after it may outlast the 12 s frame rule. The ordinary
// watchdog is disarmed; this thread waits out the 60 s cap alone (no lock, no trace row, so a stalled flush cannot hold it up) and a real
// hang in the exit still gets its dump.
static void begin_exit_timer()
{
    graphics::g_exitDisarmed.store(true, std::memory_order_release);
    const Uint64 startMs = SDL_GetTicks();
    std::thread([startMs] {
        // Elapsed time is read from the loop-exit stamp before the first sleep too: a late thread start must not add a full wait.
        for (Uint64 waited = SDL_GetTicks() - startMs; !mc2::hung::ExitTimer::due(waited); waited = SDL_GetTicks() - startMs)
            std::this_thread::sleep_for(std::chrono::milliseconds(mc2::hung::ExitTimer::kMs - waited));
        crashbundle_hang_dump("program exit made no progress for 60 s");
    }).detach();
}
static std::string_view g_exitWhy = "game_request";   // first requester wins; written once as the EXIT_REASON trace event when the frame loop ends
static void request_exit(std::string_view why) { if (!g_exit) g_exitWhy = why; g_exit = true; }
bool mc2_deferWindowClose(std::string_view why);   // code/logistics.cpp: the result pages of a win ask BACK / EXIT first
static bool g_windowCloseSeen{};   // SDL sends WINDOW_CLOSE_REQUESTED before QUIT for an X click or Alt+F4; a signal (kill, Ctrl+C, logout) sends QUIT alone
// Only a close the player asked for may wait for an answer; a signal must still end the game, so the shutdown saves the win.
static void request_window_close(std::string_view why, bool askedByPlayer = true)
{
    if (!game_editor::confirmWindowClose(why) && !(askedByPlayer && mc2_deferWindowClose(why)))
        request_exit(why);
}
static bool g_focus_lost{};   // set while the window is unfocused
static mc2::focus::RegainMeter s_focusMeter;   // [FOCUS v1]: alt-tab back -> first frame, first present, worst settle frame

// Owned by gos_render.cpp; needed here to query SDL_WINDOW_MINIMIZED so the
// background-throttle path can distinguish "window invisible" from merely
// "another window has keyboard focus" (which is normal during gameplay when
// the user clicks a chat / browser / profiler window).

// Global runtime toggle for the GPU static-prop renderer.
// Definition lives in gos_static_prop_batcher.cpp (in the gameos lib) so
// data-tool executables that link mclib but not gameos_main still resolve
// the symbol. Toggled at runtime via RAlt+0 (see handle_key_down).

// F12: the picture on the screen as a PNG in <user data>/screenshots. One at a time; a press while one is being written is ignored.
static std::atomic<bool> g_playerShotBusy{};
static void player_shot_done(mc2::czstring path, bool ok, int w, int)
{
    if (!ok) mc2::fmt::print_err("Picture not saved: {} ({})\n", mc2::fmt::safe(path), w == 0 ? "the screen could not be read" : "disk full or no write rights?");
    g_playerShotBusy = false;
}
static void save_player_picture()
{
    if (g_playerShotBusy.exchange(true)) return;
    const auto fail = [](const char* why) {
        mc2::fmt::print_err("Picture not saved: {}\n", why);
        g_playerShotBusy = false;
    };
    std::array<char, 1024> userDir{};
    if (!gos_GetUserDataDirectory(userDir)) return fail("no folder for your files");
    const std::filesystem::path dir = mc2::player_screenshot::pathFromUtf8(userDir.data()) / "screenshots";   // UTF-8, whatever the code page
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return fail("the screenshots folder cannot be made");
    static mc2::player_screenshot::Namer namer;
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    const std::string file = namer.next({local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec},
        [&](const std::string& name) { std::error_code exists; return std::filesystem::exists(dir / name, exists); });
    if (!gos::screenshot::requestPlayerPng(mc2::player_screenshot::utf8Of(dir / file).c_str(), player_shot_done)) return fail("a picture is already being taken");
}

// RAlt+<key> developer toggles. Each reports its new state on the diagnostic stream.
static void handle_key_down( const SDL_KeyboardEvent* keysym ) {
    const bool altHeld = (keysym->mod & SDL_KMOD_ALT) != 0;
    const SDL_Keycode key = SDL_GetKeyFromScancode(keysym->scancode, SDL_KMOD_NONE, false);

    if (key == SDLK_ESCAPE) {
        // The documented quit chord is RAlt+Escape (docs/modding-guide.md); LAlt+Esc belongs to Windows window cycling.
        if (!keysym->repeat && (keysym->mod & SDL_KMOD_RALT) != 0)
            request_window_close("ralt_escape");
        return;
    }
    if (key == SDLK_F12) {   // a player key, no developer switch; holding it saves one picture
        if (!keysym->repeat) save_player_picture();
        return;
    }
    if (!altHeld || key == SDLK_LALT || key == SDLK_RALT)   // Alt itself is no developer key
        return;
    if (!gosdebugkeys::altKeyAllowed(key, (keysym->mod & SDL_KMOD_SHIFT) != 0, mc2::net::active(), gosdebugkeys::devKeysOn())) {
        if (!keysym->repeat)
            mc2::fmt::print_err("[DEV_KEY v1] key=alt_{} result=refused\n", static_cast<char>(key));
        return;
    }

    if (key == SDLK_D) {
        gos_RenderEnableDebugDrawCalls();   // draw-call stepping; Escape inside that mode ends it
        return;
    }

    gosPostProcess* const post = getGosPostProcess();
    auto flip = [](bool& flag, const char* name, const char* on, const char* off) {
        flag = !flag;
        mc2::fmt::print_err("{}: {}\n", name, flag ? on : off);
    };

    switch (key) {
        case SDLK_F2:
            if (post) flip(post->showShadowDebug_, "Shadow Debug", "CSM view", "OFF");
            break;
        case SDLK_F3:
            if (post) flip(post->shadowsEnabled_, "Shadows", "ON", "OFF");
            break;
        case SDLK_F5: {
            const bool wasOn = gos_GetTerrainDrawEnabled();
            gos_SetTerrainDrawEnabled(!wasOn);
            mc2::fmt::print_err("Terrain Draw: {}\n", wasOn ? "OFF" : "ON");
            break;
        }
        case SDLK_1: {
            const float mode = gosdebugkeys::nextCementMode(gos_GetTerrainDebugMode());
            gos_SetTerrainDebugMode(mode);
            mc2::fmt::print_err("Surface Debug: {}\n",
                mode > 7.5f ? "CEMENT-WORD VIZ (R=valid, G=layer&0xFF, B=!useCementAtlas)" : "OFF");
            break;
        }
        case SDLK_4:
            if (post) {
                const auto next = gosdebugkeys::nextScreenShadow({post->screenShadowEnabled_, post->screenShadowDebug_});
                post->screenShadowEnabled_ = next.enabled;
                post->screenShadowDebug_ = next.debug;
                if (!next.enabled)
                    mc2::fmt::print_err("Screen Shadows: OFF\n");
                else if (next.debug == 0)
                    mc2::fmt::print_err("Screen Shadows: ON\n");
                else
                    mc2::fmt::print_err("Screen Shadows: DEBUG (red=terrain, green=lit, blue=shadowed, black=sky)\n");
            }
            break;
        case SDLK_5: {
            const float scale = gosdebugkeys::nextHudScale(gos_GetHudScale());
            gos_SetHudScale(scale);
            mc2::fmt::print_err("HUD Scale: {:.2f}\n", scale);
            break;
        }
        case SDLK_8: {
            const int mode = gosdebugkeys::nextSurfaceMode(gos_GetTerrainDebugMode());
            gos_SetTerrainDebugMode(static_cast<float>(mode));
            mc2::fmt::print_err("Surface Debug: {}\n", gosdebugkeys::surfaceModeLabel(mode));
            break;
        }
        case SDLK_9: {
            // The key once toggled SSAO; that path is gone, so it now cycles the GPU static-prop fragment debug view.
            gos_GpuPropsCycleDebugMode();
            const int mode = gos_GpuPropsGetDebugMode();
            mc2::fmt::print_err("GPU Props Debug: {} ({})\n", mode, gosdebugkeys::propModeLabel(mode));
            break;
        }
        case 'p':
            projectz_overlay_advance();   // steps the projectZ overlay through its candidate predicates (projectz_overlay.h)
            break;
        case 'c':
            // Crash-bundle smoke test; requires Shift as well so plain gameplay 'c' bindings never reach it.
            if ((keysym->mod & SDL_KMOD_SHIFT) != 0)
                crashbundle_trigger_test_crash();
            break;
    }
}

// Hands one event to the only consumer its type has; every route ends in a return and unknown types are ignored.
// process_events has already served the display watch and ImGui, and dropped input that came while the window was unfocused.
static void route_event(const SDL_Event& event)
{
    switch (const Uint32 kind = event.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            if (kind == SDL_EVENT_KEY_DOWN)
                handle_key_down(&event.key);   // developer keys come first; the game reads the key as well
            return input::handleKeyEvent(&event);
        case SDL_EVENT_MOUSE_MOTION:
            return input::handleMouseMotion(&event);
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            return input::handleMouseButton(&event);
        case SDL_EVENT_MOUSE_WHEEL:
            return input::handleMouseWheel(&event);
        case SDL_EVENT_GAMEPAD_ADDED:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_REMOVED:
            return gos::gamepad::handleEvent(event);
        case SDL_EVENT_JOYSTICK_ADDED:
        case SDL_EVENT_JOYSTICK_REMOVED:
            return gos::joystick::handleEvent(&event);
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            g_windowCloseSeen = true;
            return;
        case SDL_EVENT_QUIT:   // WM_CLOSE / Alt+F4; the editor may refuse, so the event loop goes on
            return request_window_close("sdl_quit", std::exchange(g_windowCloseSeen, false));
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: {
            float w = static_cast<float>(event.window.data1);
            float h = static_cast<float>(event.window.data2);

            // FREE-RESIZE-1: refresh the physical drawable size — every
            // per-frame consumer (postprocess FBO resize in draw_screen,
            // UI canvas box, mouse normalize, camera aspect) keys off
            // Environment.drawableWidth/Height, so updating them + the
            // ImGui display size is the whole live-resize story. The
            // logical 800x600 canvas (Environment.screenWidth) stays
            // untouched by design.
            {
                extern SDL_Window* g_sdl_window;
                if (g_sdl_window) {
                    SDL_GetWindowSizeInPixels(g_sdl_window,
                        &Environment.drawableWidth, &Environment.drawableHeight);
#ifdef MC2_IMGUI
                    GuiRuntime::NotifyResize(
                        Environment.drawableWidth, Environment.drawableHeight,
                        Environment.screenWidth, Environment.screenHeight);
#endif
                }
            }
            graphics::mouse_grab(graphics::MouseGrab::Reapply);
            graphics::apply_os_cursor_policy("resize", !g_focus_lost);
            MC2_LOG(Core, Debug, "resize event: w: {:f} h:{:f}", w, h);
            return;
        }
        case SDL_EVENT_WINDOW_MOVED:
            graphics::mouse_grab(graphics::MouseGrab::Reapply);
            return;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            graphics::main_phase("focus_gained");
            s_focusMeter.gained(SDL_GetTicks());
            mc2::platform::NoteWindowRequest(mc2::platform::WindowRequest::FocusGained);
            graphics::window_checkpoint("focus_gained_before");
            graphics::window_checkpoint("focus_gained_after", true);
            graphics::apply_pending_fullscreen(graphics::getSDLWindow());
            graphics::mouse_grab(graphics::MouseGrab::Take);
            graphics::apply_os_cursor_policy("focus_gained", true);
            g_focus_lost = false;
            input::setInputFocus(true);
            return;
        case SDL_EVENT_WINDOW_MOUSE_ENTER:
            graphics::apply_os_cursor_policy("enter", !g_focus_lost);
            return;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            graphics::main_phase("focus_lost");
            s_focusMeter.lost(SDL_GetTicks());
            mc2::platform::NoteWindowRequest(mc2::platform::WindowRequest::FocusLost);
            graphics::window_checkpoint("focus_lost");
            // Release the grab so switching to another window works.
            graphics::mouse_grab(graphics::MouseGrab::Release);
            graphics::apply_os_cursor_policy("focus_lost", false);
            ::g_focus_lost = true;
            input::setInputFocus(false);
            gos::gamepad::handleEvent(event);
            return;
    }
}

void process_events( void ) {

    input::beginUpdateMouseState();

#if defined(MC2_VULKAN)
    mc2::platform::WatchDisplayChanges(mc2vk::notifyDisplayChanged);
#endif
    for (SDL_Event event; SDL_PollEvent(&event);) {
#ifdef MC2_VULKAN
        // Observe display notifications before the unfocused-input filter.
        const bool displayChange = (event.type >= SDL_EVENT_DISPLAY_FIRST && event.type <= SDL_EVENT_DISPLAY_LAST) ||
            event.type == SDL_EVENT_WINDOW_MOVED || event.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED;
        if (displayChange) mc2vk::notifyDisplayChanged();
        if (displayChange || event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
            gos_InvalidateVisibleRect();
#endif
#ifdef MC2_IMGUI
        if (g_imguiInitialized) {
            ImGui_ImplSDL3_ProcessEvent(&event);
        }
#endif
        // An unplugged headset must be noticed in the background too.
        if (event.type == SDL_EVENT_AUDIO_DEVICE_REMOVED) gosAudio_DeviceRemoved(event.adevice.which, SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
        // While unfocused, input events are dropped but window events still pass,
        // so that gaining focus is seen and clears the flag.
        // Closing always works: SDL_EVENT_QUIT (WM_CLOSE, taskbar close) is never input.
        if (g_focus_lost && !(event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) && event.type != SDL_EVENT_QUIT
            && event.type != SDL_EVENT_GAMEPAD_ADDED && event.type != SDL_EVENT_GAMEPAD_REMOVED
            && event.type != SDL_EVENT_JOYSTICK_ADDED && event.type != SDL_EVENT_JOYSTICK_REMOVED) {
            continue;
        }

        route_event(event);
    }

    if (const auto reason = game_editor::takeConfirmedWindowClose(); !reason.empty())
        request_exit(reason);

    graphics::note_real_pump();
    input::updateMouseState();
    input::updateKeyboardState();
}

extern bool g_disable_quads;   // owned by the quad renderer

// META-FIX design D (MC2_RES_ASSERT) chokepoint (ii): per-frame frame-level
// resolution contract. Only called when the gate is armed (default OFF =
// tier1 byte-identical; the call site is one static-latch bool test).
//   (a) HUD clamp invariant — while gos_GetHudResClampEnabled() the logical
//       canvas (Environment.screenWidth/Height) is exactly 800x600. Catches
//       the HUD-RES-CLAMP merge-drop class at runtime (the handleEvents
//       `Environment.screenWidth = width_` rewrite un-clamps on the first
//       mode change if the gos_SetScreenMode clamp is lost).
//   (b) drawable validity + freshness — the cached Environment.drawable* is
//       positive and matches a fresh graphics::drawable_extent probe.
//       3-frame grace: the cache refreshes only in handleEvents, so a
//       WM-initiated resize between events must not false-fatal.
//   (c) #49 windowed oracle — an MC2_WINDOWED boot with MC2_WIDTH/MC2_HEIGHT
//       must keep the requested physical drawable (the pre-fix #49 trap
//       forced the window back to 800x600 and passed every self-consistent
//       check). Downgraded to a non-fatal note when the desktop is smaller
//       than the request (SDL clamps legitimately there).
static void mc2resFrameAudit(int viewport_w, int viewport_h)
{
    char resDetail[192];

    // (a) HUD clamp invariant.
    if (gos_GetHudResClampEnabled() &&
        (Environment.screenWidth != 800 || Environment.screenHeight != 600))
    {
        mc2::fmt::to_buf(resDetail,
                 "screen={}x{} expected=800x600 (clamp enabled)",
                 Environment.screenWidth, Environment.screenHeight);
        mc2res::violation("hud_clamp", resDetail);
    }

    // (b) drawable validity + freshness (3-frame grace).
    if (viewport_w <= 0 || viewport_h <= 0)
    {
        mc2::fmt::to_buf(resDetail,
                 "drawable={}x{} (must be positive)", viewport_w, viewport_h);
        mc2res::violation("drawable_nonpositive", resDetail);
    }
    else
    {
        int probeW = 0, probeH = 0;
        static int s_staleFrames = 0;
        if (gos_ProbeDrawableSize(&probeW, &probeH))
        {
            if (probeW != viewport_w || probeH != viewport_h)
            {
                if (++s_staleFrames > 3)
                {
                    mc2::fmt::to_buf(resDetail,
                             "cached={}x{} probe={}x{} for {} frames",
                             viewport_w, viewport_h, probeW, probeH,
                             s_staleFrames);
                    s_staleFrames = 0;
                    mc2res::violation("drawable_stale", resDetail);
                }
            }
            else
                s_staleFrames = 0;
        }
    }

    // (c) #49 windowed-resolution oracle.
    static const int s_reqW = mc2::gate::get<"MC2_WIDTH">();
    static const int s_reqH = mc2::gate::get<"MC2_HEIGHT">();
    static const bool s_windowed = mc2::gate::get<"MC2_WINDOWED">();
    if (s_windowed && s_reqW > 0 && s_reqH > 0)
    {
        static int s_oracleFrames = 0;
        if (viewport_w != s_reqW || viewport_h != s_reqH)
        {
            if (++s_oracleFrames > 3)
            {
                s_oracleFrames = 0;
                bool desktopSmaller = false;
                const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
                if (dm) desktopSmaller = (dm->w < s_reqW || dm->h < s_reqH);
                mc2::fmt::to_buf(resDetail,
                         "drawable={}x{} requested={}x{} (MC2_WINDOWED)",
                         viewport_w, viewport_h, s_reqW, s_reqH);
                if (desktopSmaller)
                    mc2res::note("windowed_size_desktop_clamp", resDetail);
                else
                    mc2res::violation("windowed_size", resDetail);
            }
        }
        else
            s_oracleFrames = 0;
    }
}

// Draws one complete frame, up to but not including the present. Never runs with --headless.
static void draw_screen()
{
    g_disable_quads = false;   // quads are drawn again each frame

    gosPostProcess* pp = getGosPostProcess();

    // Apply validation mode feature overrides
    if (pp && getValidateConfig().enabled) {
        ValidateConfig& vc = getValidateConfig();
        if (vc.shadowsOverride >= 0) pp->shadowsEnabled_ = vc.shadowsOverride;
    }


    const int viewport_w = Environment.drawableWidth, viewport_h = Environment.drawableHeight;

	// META-FIX design D (MC2_RES_ASSERT): per-frame resolution contract audit.
	// Default OFF = one static bool test, tier1 byte-identical.
	if (mc2res::armed())
		mc2resFrameAudit(viewport_w, viewport_h);

    if (pp) {
        mc2_hitch2::Scope hitchBegin("draw.ppBeginScene");
        pp->resize(viewport_w, viewport_h);
        pp->beginScene();
    }


    // Render state is not reset here; each pass sets what it needs.

    // Blue-grey sky during gameplay, black for menus/loading/mech bay
    // Uses previous frame's terrain flag (set during rendering, cleared in beginScene)
    {
        gosPostProcess* ppClear = getGosPostProcess();
        const bool blueGrey = ppClear && ppClear->prevFrameHadTerrain_;
        // The terrain island CLEARs shared color0/normal/depth first; the GL scene FBO is not cleared.
        if (blueGrey)
            mc2_vk_terrain_set_native_prefix_clear_color(0.55f, 0.62f, 0.72f, 1.0f);
        else
            mc2_vk_terrain_set_native_prefix_clear_color(0.0f, 0.0f, 0.0f, 1.0f);
        // No terrain last frame (menu, loading, mech bay): nothing will clear the shared scene before the first island draws, so clear it now. A frame
        // with terrain is cleared by the terrain pass, or by the terrain flush's own guarantee.
        if (!blueGrey) {
            mc2_hitch2::Scope hitchClear("draw.sceneClear");
            (void)mc2_vk_scene_clear(ppClear ? ppClear->getWidth() : viewport_w,
                                              ppClear ? ppClear->getHeight() : viewport_h);
        }
    }

    // Skybox disabled — terrain fog provides atmosphere, bright sky looked jarring

    {
        ZoneScopedN("Camera.UpdateRenderers");
        // GAME-EDITOR-RENDER-FRAME-DRIVER-1 (Slice 6): gated A/B adoption of the
        // shared RenderFrameDriver seam. Default OFF — MC2_RENDER_FRAME_DRIVER
        // unset keeps the EXACT inline trio below (tier1 smoke stays
        // byte-identical). Set MC2_RENDER_FRAME_DRIVER=1 to route the game's
        // world dispatch through the same RenderFrameDriver_RenderWorld the
        // editor adopts unconditionally, proving the seam is genuinely shared.
        // Exit criteria to flip default-ON + delete the inline path: a build +
        // tier1 smoke A/B that is byte-identical with the gate OFF vs ON.
        // The Tracy sub-zones and frameBannerTick stay OUTSIDE the seam (they
        // are game-only), so both branches keep them identically.
        static const bool s_useRenderFrameDriver = false;
        if (s_useRenderFrameDriver) {
            RenderFrameDesc rfd;
            rfd.host = RenderHostKind::Game;
            RenderFrameDriver_RenderWorld(rfd);
        } else {
            { ZoneScopedN("Camera.UpdateRenderers gos_RendererBeginFrame"); mc2_hitch2::Scope hitchBeginFrame("draw.rendererBeginFrame"); gos_RendererBeginFrame(); }
            { mc2_hitch2::Scope hitchRenderers("draw.updateRenderers"); Environment.UpdateRenderers(); }
            if (mc2::warmup::warming() && mc2::warmup::g_overlay) {   // warm-up frame: the loading screen stays over the world
                gos_SetRenderState(gos_State_IsHUD, 1);
                mc2::warmup::g_overlay();
                gos_SetRenderState(gos_State_IsHUD, 0);
            }
            { ZoneScopedN("Camera.UpdateRenderers gos_RendererEndFrame"); mc2_hitch2::Scope hitchEnd("draw.rendererEndFrame"); gos_RendererEndFrame(); }
        }
        gosAudio_FocusTick(gos_WindowUnfocused());
        { mc2_hitch2::Scope hitchBanner("draw.banner"); RenderWorld::frameBannerTick(); }  // M1 Task 14 (m2 fix: post-EndFrame)
    }


    // Composite post-processed scene to default framebuffer
    if (pp) {
        render_contract::noteRenderPass(render_contract::PassIdentity::PostProcess,
                                        "gosPostProcess_endScene");
        // [RENDER_PASS_TIME v1] post = whole endScene chain (HZB/SSAO/screen
        // shadow/shoreline/godrays/bloom/composite). Single outer scope: the
        // inner stages call each other, and GL_TIME_ELAPSED cannot nest.
        render_contract::beginPassScope(render_contract::PassIdentity::PostProcess,
                                        "gosPostProcess_endScene");
        { mc2_hitch2::Scope hitchPost("draw.post"); pp->endScene(); }
        render_contract::endPassScope(render_contract::PassIdentity::PostProcess,
                                      "gosPostProcess_endScene");
    }

    // Stage 2.E visual-diff capture hook. Must fire AFTER pp->endScene() so the
    // default framebuffer holds scene+post-process, but BEFORE projectz_overlay
    // and HUD replay so neither leaks into the captured TGA. Default-off
    // (early-return when MC2_VISUAL_DIFF_CAPTURE is unset).
    mc2_hitch2::Scope hitchDiag("draw.diagTicks");
    VisualDiff::onFrameTick();

    // Tier 5: in-process RenderDoc capture trigger. Default-off; activates
    // only when MC2_RDC_CAPTURE_FRAME is set. Shares the post-PP / pre-HUD
    // seam with VisualDiff so the captured frame matches visual-diff
    // semantics (intro-complete + N frames). See gos_rdoc_capture.h.
    RdocCapture::onFrameTick();

    // ProjectZ debug overlay (RAlt+P): drawn on the default framebuffer
    // AFTER post-process composite and BEFORE HUD replay so it sits over the
    // scene but below the HUD. No-op when overlay is off (default).
    projectz_overlay_render(Environment.drawableWidth, Environment.drawableHeight);
    hitchDiag.end();

    // Replay buffered HUD draws to FB 0 (after post-process)
    { mc2_hitch2::Scope hitchHud("draw.hudFlush"); gos_RendererFlushHUDBatch(); }

#ifdef MC2_IMGUI
    // FB 0 depth starts at 1.0 (GL default); only sceneFBO_ gets cleared during
    // draw_screen().  Post-ImGui 3D camera renders (encyclopedia mech viewer) use
    // GL_GEQUAL (reverse-Z), so fragments at depth 0.x all fail "0.x >= 1.0".
    // Clear to 0.0 (reverse-Z far) once per frame so the depth test passes.



    { mc2_hitch2::Scope hitchGui("draw.guiRender"); GuiRuntime::Render(); }
#endif
}

extern float frameRate;   // measured fps, owned by the frame timer


// External linkage: the gameosmain_*.cpp pieces call startup_phase().
    // Startup phase timing. Anchor at the top of main(). Cheap printfs --
    // total cost is microseconds, but the signal for triage is high.
    Uint64 g_startup_t0 = 0;
    double startup_elapsed() {
        const Uint64 now = SDL_GetPerformanceCounter();
        const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
        return static_cast<double>((now - g_startup_t0)) / freq;
    }
    void startup_phase(std::string_view name) {
        static double firstAudio = -1.0;
        const double elapsed = startup_elapsed();
        if (name == "first_audio_queued") {
            if (firstAudio >= 0.0) return;
            firstAudio = elapsed;
        }
        const std::string nameZ(name);   // printf / emitTiming take a NUL-terminated string
        mc2::fmt::print_out("[TIME] t={:6.2f}s  phase={}\n", elapsed, nameZ.c_str());
        if (name == "first_frame_presented")
            mc2::fmt::print_out("[STARTUP] first_present_s={:.3f} first_audio_queued_s={:.3f}\n", elapsed, firstAudio);
        if (SmokeMode::state().enabled) {
            // Emit canonical smoke-line for the same milestone.
            SmokeMode::emitTiming(nameZ.c_str());
        }
    }
// (end of the startup phase helpers)

// Mission-load phase timing. Exposed (file-scope linkage, not namespaced)
// so code/mission.cpp can declare these by forward-decl and call into them
// without a new header. Pattern mirrors the startup timing above.
static Uint64 g_mission_t0 = 0;
static unsigned g_missionTraceFrames = 5;
static Uint64 g_missionReadyTrace = 0;
static graphics::RenderWindowHandle g_loadingWindow = nullptr;
static void (*g_loadingDraw)() = nullptr;

void graphics::set_loading_draw(void (*draw)()) { g_loadingDraw = draw; }

static const bool kLoadingRepresent = true;

// The first image of a launch: the engine loads for a few seconds before the intro movie can play, so the (full-screen) window is
// mapped only once this is presented, and it keeps presenting through the load.
static void startupSplashDraw()
{
    float w = 0.0f, h = 0.0f;
    if (!GuiRuntime::GetDisplaySize(w, h)) return;
    GuiRuntime::DrawUiText(0.0f, h * 0.5f - 60.0f, w, 72.0f, "MECHCOMMANDER 2", 0xFFD8D8D8, 48, 2, "agency_bold");
    const unsigned dots = graphics::loading_dots(SDL_GetTicks());
    const std::string label = "LOADING " + std::string(dots, '.') + std::string(3 - dots, ' ');   // fixed width: the text stays centred
    GuiRuntime::DrawUiText(0.0f, h * 0.5f + 20.0f, w, 28.0f, label.c_str(), 0xFF7A7A7A, 20, 2, "agency");
}

void graphics::redraw_loading_screen()
{
    if (!kLoadingRepresent || !g_loadingWindow || !g_loadingDraw || loading_phase().empty()) return;
    static Uint64 lastDraw = 0;
    static bool drawing = false;
    const auto now = SDL_GetTicks();
    if (drawing || now - lastDraw < 100) return;
    // A wait inside a renderer frame (a pipeline built mid-draw) must not start a second frame on top of it.
    if (mc2::load::g_rendererFrameDepth.load(std::memory_order_relaxed) > 0) return;
    lastDraw = now;
    drawing = true;
    // Only explicit safe checkpoints enter here: no world update, input or resource-loading callback.
    mc2vk::present_thread::waitSealed();
    auto* pp = getGosPostProcess();
    // Match the scene targets to the drawable as draw_screen does. A load can run before the first draw_screen (--mission), with targets still at the
    // window's point size; on a HiDPI drawable the composite then declines every loading present and the 240-frame budget ends the session.
    if (pp) {
        const graphics::PixelExtent area = graphics::drawable_extent(g_loadingWindow);
        pp->resize(area.width, area.height);
    }
    // The startup splash stays off the scene begin: it would decode the 4K menu sky before the first image, a multi-second wait.
    const bool splash = (g_loadingDraw == startupSplashDraw);
    if (pp && !splash) pp->beginScene();
    (void)mc2_vk_scene_clear(pp ? pp->getWidth() : Environment.drawableWidth,
                            pp ? pp->getHeight() : Environment.drawableHeight);
    gos_RendererBeginFrame();
    gos_SetRenderState(gos_State_IsHUD, 1);
    const bool resumeUiFrame = GuiRuntime::FrameActive();
    if (!resumeUiFrame) GuiRuntime::NewFrame();
    g_loadingDraw();
    gos_SetRenderState(gos_State_IsHUD, 0);
    gos_RendererEndFrame();
    if (pp) pp->endScene();
    gos_RendererFlushHUDBatch();
    // Menu fonts are ImGui draws; synchronous loading presents need that pass too.
    GuiRuntime::Render();
    // The present owns a frame boundary; retain the ordinary host clocks and handle retirement.
    gos::host::advanceFrameCounter();
    gos::host::presentOrSwap(g_loadingWindow, g_mc2RenderFrame);
    graphics::note_loading_present();
    mc2vk::present_thread::waitSealed();
    gos::host::retirePresentHandles(g_mc2RenderFrame);
    if (resumeUiFrame) GuiRuntime::NewFrame();
    drawing = false;
}

// Loading runs on the window's main thread. Service OS messages without
// dispatching game input against the partially constructed mission.
extern "C" void mission_load_pump()
{
    // Phase transitions and individual terrain objects advance a cold load.
    // Window redraws alone must not keep a stalled loader alive.
    mc2::net::missionLoadCheckpoint();
    graphics::pump_loading_events();
    if (SmokeMode::state().headless) return;
    static mc2::loadpump::CursorThrottle cursorThrottle;
    if (!cursorThrottle.due(SDL_GetTicks())) return;
    graphics::redraw_loading_screen();
    // The sprite cannot advance during synchronous loading; use the OS arrow.
    // The central policy preserves the unattended harness cursor guard.
    graphics::apply_os_cursor_policy("mission_load", false);
}

// LOAD-PHASE-FACTS-1: coarse wall-clock phase breakdown for the mission-load
// critical path (FST/pak parse, texture prewarm, object/actor spawn, etc).
// Cheap fixed-size ring of (name, elapsed_ms) pairs recorded by every
// mission_phase_mark() call; overhead is a handful of printf-equivalent
// stores per mission load (~microseconds total) so this stays always-on,
// no gate needed. Consolidated into one [LOAD_PHASES v1] line at
// mission_phase_report(), called from Mission::start() right after
// mission_ready is marked.
namespace {
    struct LoadPhaseSample { const char* name; double t_ms; };
    static const int kMaxLoadPhaseSamples = 16;
    static LoadPhaseSample g_loadPhaseSamples[kMaxLoadPhaseSamples];
    static int g_loadPhaseCount = 0;
}

// The mission ended (Mission::destroy): the warm-up state and the spare host-memory reservation belong to that mission.
static void mission_phase_unload()
{
    mc2::warmup::reset();
    if (auto* ctx = mc2vk::engineVulkanContextIfValid()) ctx->releaseSpareHostBlock();
}

extern "C" void mission_phase_begin()
{
    mission_phase_unload();   // a load that began without a clean end (a failed load, a multiplayer drop) leaves nothing behind either
    mc2::gpumem::logMission("load_start");   // the menu's share, or what the mission before left behind
    if (SmokeMode::state().enabled)
        if (const int hold = mc2::gate::get<"MC2_SMOKE_MISSION_HOLD_SECS">(); hold > 0) SDL_Delay(static_cast<Uint32>(hold) * 1000u);
    mc2::vfs::reportPakIo("before_mission");   // everything since process start (startup, menus, earlier loads)
    mc2::vfs::resetPakIo();
    if (!graphics::loading_phase().empty())   // a load that returned early (a multiplayer drop) never reached mission_phase_report
        graphics::end_loading_events();
    graphics::loadProgressHook = &mc2::net::missionLoadCheckpoint;
    graphics::begin_loading_events();
    mc2::loadpump::meter.mission.begin(SDL_GetTicks(), "mission_load_start", SmokeMode::state().headless);
    mission_load_pump();
    g_missionTraceFrames = 5;
    g_missionReadyTrace = 0;
    g_mission_t0 = SDL_GetPerformanceCounter();
    const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
    (void)freq; // suppress unused-var if compiler gets clever
    mc2::fmt::print_out("[MISSION] t=  0.00s  phase=mission_load_start\n");
    g_loadPhaseCount = 0;
    mc2::load::begin();
}

extern "C" void mission_phase_mark(mc2::czstring name)
{
    if (strcmp(name, "mission_destroy") == 0) { mission_phase_unload(); return; }   // Mission::destroy: not a load phase, no load metrics
    mission_load_pump();
    graphics::loading_events_phase(name);
    auto& pumpScope = mc2::loadpump::meter.mission;
    pumpScope.mark(SDL_GetTicks(), name);
    if (strcmp(name, "mission_ready") == 0) pumpScope.end(SDL_GetTicks());
    const Uint64 now = SDL_GetPerformanceCounter();
    const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
    const double elapsed = static_cast<double>((now - g_mission_t0)) / freq;
    mc2::fmt::print_out("[MISSION] t={:6.2f}s  phase={}\n", elapsed, mc2::fmt::safe(name));

    if (g_loadPhaseCount < kMaxLoadPhaseSamples) {
        g_loadPhaseSamples[g_loadPhaseCount].name = name;
        g_loadPhaseSamples[g_loadPhaseCount].t_ms = elapsed * 1000.0;
        g_loadPhaseCount++;
    }
}

// One line per warm-up edge: the sim tick (`turn`), the engine frame counter and the process memory, so the warm-up's effect on each is read, not assumed.
#ifdef _WIN32
extern "C" __declspec(dllimport) int __stdcall K32GetProcessMemoryInfo(void* process, void* counters, unsigned long cb);
#endif
extern long turn;   // code/mission: the sim tick
static void warmupProbe(const char* edge)
{
    double wsMb = -1.0, privMb = -1.0;
#ifdef _WIN32
    struct Counters { unsigned long cb, pageFaults; size_t peakWs, ws, qpp, qp, qnpp, qnp, pagefile, peakPagefile, priv; } c{};
    c.cb = sizeof c;
    if (K32GetProcessMemoryInfo(reinterpret_cast<void*>(static_cast<intptr_t>(-1)), &c, sizeof c)) { wsMb = c.ws / 1048576.0; privMb = c.priv / 1048576.0; }
#endif
    mc2::fmt::print_out("[WARMUP_PROBE] edge={} turn={} frame={} ws_mb={:.1f} private_mb={:.1f}\n", edge, static_cast<long>(turn), g_mc2FrameCounter.load(std::memory_order_relaxed), wsMb, privMb);
}

// LOAD-PHASE-FACTS-1: emit one consolidated line summarizing the phase
// breakdown recorded since mission_phase_begin(). Each phaseN=NAME:MS is
// the wall-clock delta since the PREVIOUS mark (or since mission_load_start
// for the first mark), so the numbers sum to the final mark's total.
extern "C" void mission_phase_report()
{
    mc2::vfs::flushContentDigests();   // digests taken after the terrain-objects flush (later load phases) stay for the next start
    mc2::vfs::reportPakIo();
    mc2::platform::LogMissIndexSummary();
    graphics::main_phase("mission_load_end_events");
    graphics::end_loading_events();
    if (!SmokeMode::state().headless && g_loadingWindow) {
        // The frames from here are rendered behind the loading screen, sim paused, until they run steady (mission_warmup.h).
        // The reservation comes first: its ~100 ms is not a warm frame's time.
        warmupProbe("before_reserve");
        graphics::main_phase("mission_load_reserve_spare");
        if (auto* ctx = mc2vk::engineVulkanContextIfValid()) ctx->reserveSpareHostBlock();
        warmupProbe("arm");   // a new memory block mid-play is a ~90 ms frame
        graphics::main_phase("mission_load_warmup_arm");
        mc2::warmup::arm(g_loadingDraw, SDL_GetPerformanceCounter());
    }
    graphics::main_phase("mission_load_report");
    graphics::set_loading_draw(nullptr);
    if (g_sdl_window)
        graphics::apply_os_cursor_policy("mission_ready", !g_focus_lost);
    g_missionTraceFrames = 0;
    char buf[1024];
    int off = 0;
    double prev_ms = 0.0;
    const double total_ms = (g_loadPhaseCount > 0) ? g_loadPhaseSamples[g_loadPhaseCount - 1].t_ms : 0.0;

    off += mc2::fmt::to_buf_n(buf + off, sizeof(buf) - off, "[LOAD_PHASES v1] total={:.1f}ms", total_ms);
    for (int i = 0; i < g_loadPhaseCount && off < static_cast<int>(sizeof(buf)); i++) {
        const double delta_ms = g_loadPhaseSamples[i].t_ms - prev_ms;
        off += mc2::fmt::to_buf_n(buf + off, sizeof(buf) - off, " phase{}={}:{:.1f}ms",
                         i + 1, mc2::fmt::safe(g_loadPhaseSamples[i].name), delta_ms);
        prev_ms = g_loadPhaseSamples[i].t_ms;
    }
    std::printf("%s\n", buf);
    const auto& pumpScope = mc2::loadpump::meter.mission;
    if (mc2_diag::tagRequested("LOAD_PUMP"))
        MC2_LOG(Io, Info, "[LOAD_PUMP v1] max_gap_ms={} phase={} scope=mission mode={} services={}",
            pumpScope.maxGap, pumpScope.worst, pumpScope.attempted ? "attempted-pump" : "actual-service", pumpScope.services);
    {
        const auto scopes = mc2::load::report();
        if (mc2_diag::tagRequested("LOAD_SCOPES")) std::printf("[LOAD_SCOPES v1]%s\n", scopes.scopes.c_str());
        std::printf("[LOAD_SPLIT v1]%s phase_delta_ms=%.3f\n", scopes.split.c_str(), scopes.total / 1e6 - total_ms);   // parsed by smoke_lib/logparse.py (load split)
        if (mc2_diag::tagRequested("LOAD_TOP")) std::printf("[LOAD_TOP v1]%s\n", scopes.top.c_str());
    }
    fflush(stdout);
    // Mission load is over: the GPU memory every later frame starts from (the smoke report's load-end VRAM line).
    mc2::gpumem::log("load_end");
    g_missionReadyTrace = SDL_GetPerformanceCounter();
    graphics::main_phase("mission_start_after_report");
}

#if !defined(DISABLE_GAMEOS_MAIN)
namespace {

}  // namespace

// Engine entry: gate / log / config bring-up, the window and render context, the frame loop and the shutdown.
// The early-exit checks, the gate invalidation, the [CONFIG v1] dump and every other ordering-critical statement stay
// here in their original order; the large self-contained blocks are the file-static helpers above, called at the
// same points.
#if defined(PLATFORM_WINDOWS) && !defined(DISABLE_GAMEOS_MAIN)
// 1570: an update that was cut off (a kill, a power cut) leaves state.txt at "applying". Before anything opens a game file: start the helper copy
// of the working folder, which finishes or undoes it and starts the game again, and quit. True = the game quits. A helper that cannot be
// started never stops the game. Not in tests, lane or editor starts, not while another game or a helper of this folder runs, and at most
// maxResumeTries helper starts in all (the helper clears the count when it ends), so game and helper never loop.
static bool resumeStoppedUpdate(int argc, char** argv)
{
    namespace up = mc2::updater;
    bool editor = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--headless")) return false;
        if (!std::strcmp(argv[i], "--editor")) editor = true;   // the Mission Editor start: no recovery, but a live helper still blocks it
    }
    for (const char* name : {"MC2_DEV", "MC2_SMOKE_MODE", "MC2_INPUT_SCRIPT"})
        if (const char* v = std::getenv(name); v && *v) return false;
    std::error_code ec;
    const std::filesystem::path game = std::filesystem::absolute(".", ec).lexically_normal();
    if (ec) return false;
    HANDLE helper = OpenMutexW(SYNCHRONIZE, FALSE, up::lockName(L"updater", game).c_str());
    if (helper) {
        CloseHandle(helper);
        // A live helper that is swapping files: a second game would load mixed files and lock them. The mutex decides (a dead helper leaves none),
        // state.txt only says what the helper is doing; the helper's own restart comes after it wrote an end word (it writes "applying" at its start).
        // Anything else, an unreadable file too, blocks. No dialog: it would keep this exe mapped while the helper replaces it.
        std::ifstream state(up::workRoot(game) / "state.txt", std::ios::binary);
        std::string word;
        std::getline(state, word);
        while (!word.empty() && (word.back() == '\r' || word.back() == ' ')) word.pop_back();
        if (up::startAction(editor, true, word) != up::StartAction::Block) return false;
        up::writeLog(game, "a second start while the update helper swaps files: the game is being updated, it starts by itself in a moment");
        return true;
    }
    if (!std::filesystem::exists(up::workRoot(game) / "state.txt", ec)) return false;   // no helper and no update ever started
    if (up::startAction(editor, false, {}) != up::StartAction::Recover) return false;
    // The helper checks for other games and editors running from this install.
    const auto command = up::resumeCommand(game, mc2::platform::ProcessId());
    if (command.empty()) return false;
    const int tries = up::resumeTries(game);
    if (tries >= up::maxResumeTries) {
        if (tries == up::maxResumeTries && up::noteResumeTry(game))   // said once; later starts are quiet
            MessageBoxW(nullptr, L"A game update was stopped half way and the update helper could not finish it in two tries. The game starts now. "
                                 L"If it does not run, get the game again from the release page.", L"MechCommander 2", MB_OK | MB_ICONWARNING);
        return false;
    }
    if (!up::noteResumeTry(game)) return false;
    const auto child = mc2::platform::SpawnBackground(command, up::toUtf8(up::workRoot(game) / "helper-start.log").c_str(), false, false);
    return child.process != nullptr;
}
#endif

int gameos_main(int argc, char** argv)
{
#if defined(PLATFORM_WINDOWS) && !defined(DISABLE_GAMEOS_MAIN)
    if (resumeStoppedUpdate(argc, argv)) return 0;
#endif
    const bool playerLog = mc2::platform::UsePlayerLog();
    if (!playerLog) {
        setvbuf(stdout, nullptr, _IONBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
    }
    g_startup_t0 = SDL_GetPerformanceCounter();
    RenderCore::TextureService textures;
    RenderCore::TextureServiceScope textureScope(textures);
    // Gate reads resolved before this line are "pre-main" (static initialisers).
    mc2::gate::markMainEntered();
    mc2::overlap::registerThread(mc2::overlap::Owner::Main);   // thread registry: this thread owns Main (and Render)
    initDpiAwareness();

    // Player-facing release name (window title and first log line): matches project(mc2 VERSION) in CMakeLists.txt.
    std::printf("[VERSION] %s build=%s\n", kReleaseName, MC2_BUILD_FP_LITERAL);

    {   // the vfs digest cache key carries the build id (install-drift-audit 5.2); the prop-mesh cache is content-keyed and survives deploys
        const auto fp = std::string_view(MC2_BUILD_FP_LITERAL);
        const uint64_t buildKey = mc2::content::fastHash({reinterpret_cast<const uint8_t*>(fp.data()), fp.size()});
        mc2::vfs::setDigestBuildKey(buildKey);
    }
    mc2::gate::enableEnvPolicy();   // player run: non-player gates serve defaults unless MC2_DEV=1
#ifdef PLATFORM_WINDOWS
    initPlayerSettings();
#endif
    mc2::gate::reportEnvPolicy(stdout);
    if (gosdebugkeys::devKeysOn()) std::printf("[DEV_KEY v1] developer keys on (MC2_DEV, MC2_DEBUG_KEYS or editor)\n");
    if (mc2::gate::envPolicyActive()) {   // player runs only: dev/lane runs (MC2_DEV=1) never delete from the shared user cache
        std::array<char, 1024> userDir{};
        if (gos_GetUserDataDirectory(userDir)) {
            const auto swept = mc2cache::sweepUserCache(userDir.data());
            if (swept.removedFiles) std::printf("[USER_CACHE] swept files=%llu bytes=%llu families=%zu\n", static_cast<unsigned long long>(swept.removedFiles),
                static_cast<unsigned long long>(swept.removedBytes), swept.removedFamilies.size());
        }
    }
    try { mc2::net::configure(argc, argv); }
    catch (const std::exception& error) { std::fprintf(stderr, "Invalid multiplayer argument: %s\n", error.what()); return 2; }

#ifndef PLATFORM_WINDOWS
    const auto xdgRoot = [](std::string_view value, std::string_view fallback) {
        // MC2_USER_DIR (see GetUserDataDirectory) keeps config, cache and state together under one isolated root.
        if (const std::string userRoot = mc2::gate::str<"MC2_USER_DIR">(); std::filesystem::path(userRoot).is_absolute()) {
            std::string leaf = std::filesystem::path(fallback).filename().string();
            if (!leaf.empty() && leaf.front() == '.') leaf.erase(0, 1);
            return std::filesystem::path(userRoot) / leaf / "mechcommander2";
        }
        std::filesystem::path root(value);
        if (!root.is_absolute()) {
            const char* home = std::getenv("HOME");
            if (home)
                root = std::filesystem::path(home) / fallback;
        }
        if (!root.is_absolute())
            throw std::runtime_error("set HOME and XDG directories to absolute paths");
        return root / "mechcommander2";
    };
    const bool isolateNetworkLogs = !mc2::net::userDirectory.empty();
    std::string settingsStep = "the XDG cache folder";   // what failed, for the error the player sees
    try {
        mc2::platform::runtimeCacheRoot = xdgRoot(mc2::fmt::safe(std::getenv("XDG_CACHE_HOME")), ".cache");
        settingsStep = "the XDG state folder";
        mc2::platform::runtimeStateRoot = xdgRoot(mc2::fmt::safe(std::getenv("XDG_STATE_HOME")), ".local/state");
        if (!isolateNetworkLogs) {
            settingsStep = "the XDG config folder";
            mc2::net::userDirectory = xdgRoot(mc2::fmt::safe(std::getenv("XDG_CONFIG_HOME")), ".config");
            settingsStep = mc2::net::userDirectory.string();
            std::filesystem::create_directories(mc2::net::userDirectory);
            for (const char* name : {"options.cfg", "prefs.cfg", "orgprefs.cfg"}) {
                if (std::filesystem::is_regular_file(name))
                    std::filesystem::copy_file(name, mc2::net::userFile(name),
                                               std::filesystem::copy_options::skip_existing);
            }
            // A fresh profile gets the factory settings of the installation (hiprefs.cfg, else minprefs.cfg) before the
            // player settings are read below; existing user files are not replaced.
            mc2::prefs::initPreferences(mc2::net::userDirectory, ".");
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Cannot initialize user settings: %s\n", error.what());
        std::fflush(stderr);
        const std::string message = "MechCommander 2 could not set up its user settings (" + settingsStep + "):\n\n" + error.what() +
            "\n\nMake sure your home folder and the XDG_CONFIG_HOME, XDG_CACHE_HOME and XDG_STATE_HOME folders can be written to, then start the game again.";
        mc2::platform::ShowFatalDialog(message.c_str(), gos_UnattendedRunRequested());
        return 2;
    }
    initPlayerSettings();

#endif

    // First-run check: the engine runs on a stock install; without its core files startup used to
    // crash later in Mission::initTeamsAndCommanders or in the first FitIniFile read. Runs before any game file is read, on every
    // host and mode (headless, editor, player); an unattended run gets the box's answer instead of waiting.
    if (const auto missing = mc2::platform::MissingStockFiles("."); !missing.empty()) {
        const std::string message = mc2::platform::StockMissingMessage(".", missing);
        std::fprintf(stderr, "%s\n", message.c_str());
        std::fflush(stderr);
        mc2MessageBox(message.c_str(), "MechCommander 2", 0x10, 1);
        return 2;
    }

    // The saved content choice was just applied: forget every gate a static initialiser cached.
    mc2::gate::invalidateAll();

    // MC2_LOG master log gate. stdout is UNBUFFERED (above), so every
    // per-mission telemetry printf flushes synchronously -> 400ms+ console
    // hitches when stdout is connected (a console or a pipe). Default
    // (MC2_LOG unset): redirect stdout to the NUL device so NORMAL PLAY never
    // pays that cost -- all the [TAG] printf telemetry is silently discarded.
    // MC2_LOG set (to anything): keep stdout live so the smoke harness can
    // parse [SMOKE v1]/[PERF v1]/etc., and so dev + hitch-catcher.bat see
    // output. Default (MC2_LOG unset) ALSO redirects stderr to NUL: the
    // render-modernization oracle/parity telemetry ([MECH_MATERIAL_GPU],
    // [OBJBATCHER], [TERRAIN_INDIRECT_PARITY], [DRAW_PACKET_V6], [RENDER_SNAPSHOT],
    // [RENDER_WORLD], [VISIBILITY], [ENGINE_VIEW], [VIEW_UNIFORMS], ...) prints
    // periodically to stderr and spams the console + causes fflush hitches even
    // with nothing set. Crashes still land in crash.txt (gos_crashbundle writes
    // the file independently of stderr), so nothing debuggable is lost.
    // MC2_LOG=1 restores full stdout+stderr for smoke/dev/hitch-catcher
    // (scripts/run_smoke.py, scripts/run_visual_capture.py set it).
    // LOGGING-FACADE-P0 (A3): the facade parses MC2_LOG here, BEFORE the redirect,
    // and decides stream liveness: set to anything (incl. legacy "1", or a
    // "cat:level" spec) = live; unset = redirect, exactly as before.
    const bool logEnabled = mc2::log::init();
    if (!logEnabled || playerLog) mc2::platform::RedirectGameOutput(logEnabled);

#ifndef PLATFORM_WINDOWS
    if (isolateNetworkLogs)
#endif
        mc2::net::redirectLogs();
    // [CONFIG v1]: which MC2_* variables are set, what they parsed to, and the unregistered / bad ones.
    mc2::gate::dumpConfig(stderr);

    // Tier-1 instrumentation: one-line banner so every log file is
    // self-describing about which traces are enabled.
    projectz_trace_init();
    // Track A1: probe object-admission mode; emit [INSTR v1] object_admission_mode= line.
    objectAdmissionPredicate_init();
    // Track A2: probe effect-admission mode; emit [INSTR v1] effect_admission_mode= line.
    effectAdmissionPredicate_init();
    // F3 T1: probe lighting/shadow mode; emit [OBJECT_ADMISSION_PREDICATE v1] mode_select line.
    lightingShadowPredicate_init();
    // F3 T2: probe debug-overlay + selection-picking modes; emit mode_select lines.
    debugOverlayPredicate_init();
    selectionPickingPredicate_init();
    // Optional startup selftest — hard-fails on any boundary violation so the
    // operator knows immediately if the predicate body has a regression.
    {
    }
    initInstrBanner();

    crashbundle_init();
    startup_phase("process_start");

    // Join argv into one space-terminated string, the form GetGameOSEnvironment expects.
    std::string joinedArgs;
    for (int arg = 0; arg < argc; ++arg) {
        joinedArgs.append(argv[arg]).push_back(' ');
    }

    // Parse validation args before GameOS consumes the command line
    validateParseArgs(argc, argv);
    // Smoke-mode args must be parsed before GetGameOSEnvironment so any exit
    // on bad argv happens with no GL context held. The parser emits the
    // banner line when MC2_SMOKE_MODE=1.
    SmokeMode::parseArgs(argc, argv);
    SmokeMode::installAtexitSummary();

    GetGameOSEnvironment(joinedArgs.c_str());
    initRenderOptionsFromConfig();
    initResolutionFromConfig();

    joinedArgs = std::string();

    // WINDOWED-8006-1: explicit windowed-mode override (launcher "Windowed
    // mode" checkbox). Wins over options.cfg fullscreen.
    if (mc2::gate::get<"MC2_WINDOWED">()) Environment.fullScreen = 0;

    const int w = Environment.screenWidth, h = Environment.screenHeight;

    // ISSUE-49: pass the windowed boot state (options.cfg FullScreen=FALSE or
    // MC2_WINDOWED already folded into Environment.fullScreen above) so the
    // SDL window gets a resizable border for ANY windowed boot, not only when
    // the MC2_WINDOWED env var is set.
    // --headless (stage 1, docs/sim/headless-load.md): no window, device, renderer, GUI or audio; the sim runs on the frame loop's logic half.
    const bool headless = SmokeMode::state().headless;
    graphics::RenderWindowHandle win = headless ? graphics::RenderWindowHandle{} : graphics::create_window(kReleaseName, w, h,
        Environment.fullScreen == 0);
    g_loadingWindow = win;
    if(!win && !headless) {
        const std::string text = std::string("MechCommander 2 cannot open its window: the graphics driver is missing or too old. "
            "A Vulkan 1.2 capable driver is required; update the graphics driver and start the game again.\n\nSDL reports: ") +
            mc2::fmt::safe(SDL_GetError());
        std::fprintf(stderr, "%s\n", text.c_str());
        std::fflush(stderr);
        mc2MessageBox(text.c_str(), "MechCommander 2", 0x10, 1);
        return 1;
    }

    // [HUD-RES-CLAMP v1] (IN-MISSION-DETACH-1 restore): the WINDOW above is
    // created at the real options.cfg resolution (crisp ImGui/defs UI wants a
    // real-res drawable), but the legacy game logic's canvas goes back to the
    // canonical 800x600 — the legacy 2D HUD and the in-mission viewport/MVP
    // plumbing only lay out correctly at the tuned base. The UI-phase1 merge
    // dropped this clamp, which (a) reverted the HUD-scale fix and (b) fed
    // real-res Environment values into legacy in-mission math. Real drawable
    // size stays available via Environment.drawableWidth/Height and
    // GuiRuntime::GetDisplaySize. Memory: hud_scene_resolution_separation.
    Environment.screenWidth  = 800;
    Environment.screenHeight = 600;

    startup_phase("window_created");

    render_contract::initRenderPassTelemetry();   // [RENDER_PASS v1] (MC2_RENDER_PASS_TELEMETRY=1)
    render_contract::initRenderPassOrder();       // CONTRACT-3 (MC2_RENDER_PASS_ORDER=1)
    render_contract::initRenderPassScope();        // ENFORCEMENT-1 (MC2_RENDER_PASS_CONTRACT_TRACE/ASSERT=1)

    if (!headless) initVulkanBackend(win, w, h);

    startup_phase("native_device_ready");
    if (headless) gos_CreateRendererHeadless(w, h); else gos_CreateRenderer(win, w, h);
    startup_phase("renderer_created");
#ifdef MC2_IMGUI
    if (!headless) {
    GuiRuntime::Init();
    // SDL_ImplSDL3_NewFrame sets DisplaySize from SDL_GetWindowSize (logical pixels).
    // Set it explicitly here as well so the very first frame is correct even before
    // the first NewFrame call, and FramebufferScale is initialised for HiDPI paths.
    {
        const graphics::PixelExtent area = graphics::drawable_extent(win);
        GuiRuntime::NotifyResize(area.width, area.height, Environment.screenWidth, Environment.screenHeight);
    }
    }
#endif
    // RELEASE-10: every step between the window and the splash gets its own [TIME] mark, so a launch recording can attribute
    // the time before the first image (scripts/launch_timeline.py): device, renderer, GUI fonts/atlas, audio, asset scale table.
    startup_phase("gui_init_done");
    if (!headless && !gos_CreateAudioOn(mc2::earlycfg::g_audioDevice))
        MC2_LOG(Audio, Debug, "Failed to create audio");  // running without sound is allowed
    startup_phase("audio_created");

    // AssetScale must load BEFORE InitializeGameEngine — that call creates
    // main-menu widgets via aObject::init which queries the manifest for
    // the chrome-flag opt-in. Late init = manifest empty at widget load.
    AssetScale::init("data/art/asset_sizes.csv");
    startup_phase("asset_scale_loaded");
    // Engine init is a synchronous load on the window thread: open it as a load so the window keeps pumping (no "not responding"
    // ghost) until the first frame is presented (gameosmain_frame.cpp closes it there).
    if (!headless) {
        graphics::begin_loading_events();
        graphics::loading_events_phase("startup_engine_init");
        graphics::set_loading_draw(startupSplashDraw);
        graphics::redraw_loading_screen();
        graphics::show_window(win);
        startup_phase("splash_presented");
        // The pad search costs about 260 ms on the main thread; the first poll ran it inside the first frame of a direct mission start.
        // Here the splash is up and the window pumps. Done on this thread: a pad plugged in later still arrives as an SDL added event.
        gos::gamepad::init();
    }
    {
        // Startup engine init (VFS index, model cache) is a load: give the hang watchdog the load allowance, not the 12 s frame timeout.
        const graphics::HangLoadScope startupLoad;
        try { Environment.InitializeGameEngine(); }
        catch (const mc2::net::SessionStopped&) { g_exit = true; }
    }
    if (!headless) { graphics::set_loading_draw(nullptr); graphics::show_window(win); }
    if (!headless) {
        if (graphics::loading_phase().empty()) graphics::begin_loading_events();   // the main menu's begin() closes a load it finds open
        graphics::loading_events_phase("startup_first_frame");
    }
    startup_phase("engine_init_done");

    ::timing::init();

    mc2::platform::TimerResolution(true);

    static uint32_t s_hitchFrame = 0u;
#ifdef MC2_VULKAN
    if (mc2vk::engineVulkanContextValid()) {
        mc2vk::VulkanContext& vkCtx = mc2vk::getOrCreateEngineVulkanContext();
        // Recorded islands (VulkanContext::submitRecorded) record on the Render-domain pool, one island per block; with the pool off or
        // MC2_FRAME_JOBS=0 they record on this thread.
        vkCtx.setRecordExecutor({
            [] { return mc2::jobs::enabled() && frameJobsEnabled(); },
            [](int count, const std::function<void(int)>& body) {
                mc2::jobs::parallel_for(mc2::jobs::Domain::Render, count, 1, 100000, [&body](int begin, int end) { for (int i = begin; i < end; ++i) body(i); });
            },
            [] { return mc2::jobs::workerCount() + 1; }});
        vkCtx.beginFrame();   // frame 1 of the completion tracker
    }
    if (!headless) mc2vk::present_thread::start();
    if (!headless) mc2::overlap::setWaitPump(mc2vk::present_thread::pumpWindowMessages);
#endif
    bool presentJoinPending = false;
    crashbundle_session_open();   // closed below with EXIT_REASON; left open, the next launch records an unclean exit
    while (!g_exit) {   // tested between frames only: a frame that asks for the exit is still drawn and presented
        ZoneScopedN("Frame");
        mc2::battlebench::beginFrame();
        const auto benchFrameStart = mc2::battlebench::output ? mc2::battlebench::Clock::now() : mc2::battlebench::Clock::time_point{};

        const uint64_t start_tick = timing::gettickcount();
		const uint64_t frameClockStart = SDL_GetPerformanceCounter();
        mc2_hitch::BeginFrame(s_hitchFrame);
        // The frame containing mission load is excluded: time the first five
        // complete gameplay frames, with the existing hitch phase breakdown.
        const bool traceMissionFrame = g_mc2HitchEnabled && g_missionTraceFrames < 5;
        const auto missionFrameStart = traceMissionFrame ? SDL_GetPerformanceCounter() : 0;

    {
        ZoneScopedN("Frame.WaitSealed");
        graphics::main_phase("wait_sealed");
        mc2vk::present_thread::waitSealed();   // charges mc2::battlebench::WaitSealedNs inside
    }
    gos::host::recoverAsyncPresentFailure();
    if (presentJoinPending) {
        gos::host::retirePresentHandles(g_mc2RenderFrame);
        {
            ZoneScopedN("Frame.WaitWorker");
            mc2::battlebench::WaitScope waitSim(mc2::battlebench::WaitSimNs);
            const auto joinT0 = std::chrono::steady_clock::now();
            mc2::overlap::joinTail();
            mc2_hitch2::stats().simJoinNs.fetch_add(static_cast<uint64_t>(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - joinT0).count()), std::memory_order_relaxed);
        }
        presentJoinPending = false;
    }
    graphics::main_phase("logic_events");
    try { frameThrottleLogicEvents(); }
    catch (const mc2::net::SessionStopped&) { g_exit = true; break; }
        // Waiting still needs frames for input and link timing. Pace here because headless
        // skips present and a fixed smoke clock must not turn a real wait into a busy loop.
        if (mc2::net::waitingForPeer()) {
            using Clock = std::chrono::steady_clock;
            static Clock::time_point next{};
            std::this_thread::sleep_until(next);
            next = Clock::now() + std::chrono::milliseconds(16);
        }
        // Logic may have loaded another mission since the frame began.
        const bool completeMissionFrame = traceMissionFrame && g_missionTraceFrames < 5 && !g_missionReadyTrace;

        // DEV-SHELL-1: dev command socket poll. Single static-bool check when
        // MC2_DEV_SHELL unset. Commands run here, on the GL-owning main thread.
        if (gos_dev_shell::pollCommands(g_mc2FrameCounter.load(std::memory_order_relaxed)))
            g_exit = true;

        if (!headless) {   // headless: the logic half above is the whole frame
        const auto packetSequence = mc2::tick::retainRenderPacket();
        RenderCore::framePackets().retain(packetSequence);
        // Value arenas and typed frees share one CPU admission sequence. The
        // inline consumer retires here; S4 must report worker completion first.
        RenderSnapshot snap;
        {
            ZoneScopedN("ExtractRenderSnapshot");
            graphics::main_phase("extract");
            mc2::overlap::assertSimQuiescent("ExtractRenderSnapshot");
            snap = ExtractRenderSnapshot(packetSequence);
            mc2::overlap::extractRender();   // G7b K3: game render list + clock (zone ExtractRenderList)
            snap.draws = mc2::render_view::freezeDrawFrame(packetSequence);
        }
        mc2_debug_state::maybeWriteRenderState(snap);
    frameEmitDrawPackets(snap);

        // SIM-OFFPATH-2 / ENGINE-ARCH-01.8: the tick starts here and overlaps draw recording (draw_screen reads only extract-time
        // records). The pilot HUD (opt-in) still reads the possessed mech and the movers live inside
        // DrawScreen, so a frame that draws it starts its tick after the draw records (drawKickEarly). MC2_SIM_OVERLAP=0 keeps the serial loop.
        const bool earlyKick = mc2::overlap::drawKickEarly();
        if (earlyKick) mc2::overlap::beginFrameDraw();
        {
            mc2::render_view::DrawFrameScope drawFrame(*snap.draws, &snap.frameArena);
            // RenderView still borrows appearances and gosFX particle arrays.
            // Record their native draw commands before the next tick can mutate them.
            if (!earlyKick) mc2::overlap::assertSimQuiescent("DrawScreen");
            ZoneScopedN("DrawScreen");
            mc2_hitch::HitchScope _hitchRender(mc2_hitch::HitchSpanKind::PhaseRender);

#ifdef MC2_VULKAN
            vk_render_pass_timer::Arm();   // frame top, outside every submit lock (see Arm)
#endif
            graphics::main_phase("draw");
            { mc2::battlebench::WaitScope drawRec(mc2::battlebench::DrawRecordNs); draw_screen(); }
        }
        // Release copied containers and marker holders on Main before retiring
        // their CPU sequence and draining typed resource destruction.
        // Early kick: the holders (waypoint marker appearances) and the retire run after the join below, never with a tick in flight.
        const auto releaseFrameHolders = [&] {
            snap.draws.reset();
            RetireRenderSnapshot(packetSequence);
            RenderCore::framePackets().retire(packetSequence);
        };
        if (!earlyKick) releaseFrameHolders();

        // Only the recorded native commands are independent of mutable simulation state.
        if (!earlyKick) mc2::overlap::beginFrameDraw();
        // Submit while the next tick runs; recording and holder release above stay quiescent.
        if (auto* ctx = mc2vk::engineVulkanContextIfValid()) { mc2_hitch2::Scope hitchKick("draw.kick"); ctx->kick(); }

        // Wait before probes and frame counters touch live state;
        // the battle CPU timer includes any uncovered tick time rather than hiding it behind the frame cap.
        // Resource queues still commit after present, when this frame's GPU references have been submitted.
        {
            ZoneScopedN("Frame.WaitWorker");
            mc2::battlebench::WaitScope waitSim(mc2::battlebench::WaitSimNs);
            const auto joinT0 = std::chrono::steady_clock::now();
            graphics::main_phase("wait_sim");
            mc2::overlap::waitWorker();
            mc2_hitch2::stats().simJoinNs.fetch_add(static_cast<uint64_t>(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - joinT0).count()), std::memory_order_relaxed);
        }
        if (earlyKick) releaseFrameHolders();
        // Drain the graveyard only once the sim worker is joined: its commands destroy appearances and effects that
        // the worker may be referencing (AppearanceTypeList refcounts are not atomic).
        mc2::tick::retireRenderPacket(packetSequence);

        {
            // Bump the canonical frame counter.
            ZoneScopedN("Frame.AdvanceFrameCounter");
            gos::host::advanceFrameCounter();
            // [OBJECT_RECON v1] slice-2 recon-zero accumulator drain.
            // No-op cost (~1 cmp + 1 branch) when env not set.
            mc2_object_recon::drainPerFrame(g_mc2FrameCounter.load(std::memory_order_relaxed));
            projectz_frame_tick();
            projectz_overlay_begin_frame();
        }

    graphics::main_phase("frame_probes");
    frameScreenshotOracle();
    frameLoadRaceVerdict();
    frameLoadRaceProbes();
    frameCameraPark(win);

        // [RENDER_PASS_TIME v1] frame boundary: advance the query ring, poll
        // the oldest pending slot (never blocks), emit the aggregated line at
        // cadence. Placed before swap so the frame's queries are all closed.
        gos_render_pass_timer::FrameEnd();

        // [FRAME_PASS_STATS v1] frame boundary: promote this frame's per-pass
        // rows + aggregates, emit the summary line at cadence, reset. Placed
        // after the timer FrameEnd; advisory, OFF=zero cost.
        gos_frame_pass_stats::FrameEnd(static_cast<unsigned long>(g_mc2FrameCounter.load(std::memory_order_relaxed)));

    // Re-evaluated each frame so graphics settings apply immediately.
    const bool fpsCapIsSet = mc2::gate::isSet<"MC2_FPS_CAP">();
    const int fpsCapSet = fpsCapIsSet
        ? (mc2::gate::isNonEmpty<"MC2_FPS_CAP">() ? mc2::gate::get<"MC2_FPS_CAP">() : 0) : -1;
    const auto& pacing = mc2::options::current();
    SDL_DisplayMode displayMode{};
    const int displayIndex = g_sdl_window ? SDL_GetDisplayForWindow(g_sdl_window) : 0;
    bool s_vsync_active = false;
#ifdef MC2_VULKAN
    const auto& nativePresent = mc2vk::getOrCreateEnginePresentVk();
    s_vsync_active = nativePresent.valid() && nativePresent.health().present_mode == VK_PRESENT_MODE_FIFO_KHR;
#endif
    const bool editorOpen = GuiRuntime::IsEditorMode();   // read every frame: the 60 limit ends when the editor returns to the menu
    if (pacing.frameRateLimit == 6 || (s_vsync_active && (pacing.frameRateLimit != 0 || editorOpen))) {
        const SDL_DisplayID display = displayIndex ? displayIndex : SDL_GetPrimaryDisplay();
        const auto* mode = SDL_GetCurrentDisplayMode(display);
        if (!mode) mode = SDL_GetDesktopDisplayMode(display);
        if (mode) displayMode = *mode;
    }
    const int displayHz = static_cast<int>(displayMode.refresh_rate + 0.99f);   // 59.94 Hz is 60: truncating capped it one frame low
    const int s_fps_cap_menu = mc2::options::effectiveFrameCap(pacing.frameRateLimit, displayHz, fpsCapIsSet, fpsCapSet, false);
    int s_fps_cap_mission = mc2::options::effectiveFrameCap(pacing.frameRateLimit, displayHz, fpsCapIsSet, fpsCapSet, true);
    if (editorOpen) s_fps_cap_mission = mc2::options::editorFrameCap(s_fps_cap_mission);   // not written to the player's options
    if (s_vsync_active) s_fps_cap_mission = mc2::options::vsyncFrameCap(s_fps_cap_mission, displayHz, fpsCapIsSet);
    static int lastMenu = -1, lastMission = -1, lastVsync = -1, lastOption = -1;
    if (lastMenu != s_fps_cap_menu || lastMission != s_fps_cap_mission || lastVsync != s_vsync_active || lastOption != pacing.vsync) {
    mc2::fmt::print_out("[FRAMECAP] MC2_FPS_CAP={} vsync={} -- menu={} FPS mission={} FPS{}\n",
           mc2::fmt::safe(fpsCapIsSet ? mc2::gate::raw<"MC2_FPS_CAP">() : "(unset)"),   // echoed as typed
           s_vsync_active ? "ON" : "OFF",
           s_fps_cap_menu, s_fps_cap_mission,
           s_vsync_active ? " (vsync paces missions unless the limit is lower)" : "");
    lastMenu = s_fps_cap_menu; lastMission = s_fps_cap_mission; lastVsync = s_vsync_active; lastOption = pacing.vsync;
    }
    const bool asyncPresent = mc2vk::present_thread::enabled();
    if (asyncPresent) frameFrameCap(s_fps_cap_mission, s_fps_cap_menu, start_tick);
    graphics::main_phase("swap");
    frameSwapWindow(win);   // the shared host present also ends the Vulkan frame and advances the handle-slot clock
    presentJoinPending = asyncPresent;
    if (benchFrameStart != mc2::battlebench::Clock::time_point{}) mc2::battlebench::endFrame(mc2::battlebench::milliseconds(benchFrameStart));
    if (!asyncPresent) {
        frameFrameCap(s_fps_cap_mission, s_fps_cap_menu, start_tick);
        mc2::overlap::joinTail();
    }
        } else {
            mc2::overlap::beginFrameDraw(); // keep the early worker path active in headless determinism/save harnesses
            mc2::overlap::waitWorker();
            gos::host::advanceFrameCounter();
            mc2::overlap::joinTail();
        }   // !headless

        FrameMark;
#ifdef MC2_VULKAN
        { mc2_hitch2::Scope hitchDesc("tail.reportDescWrites"); mc2vk::reportDescWrites(); }
#endif
        { mc2_hitch2::Scope hitchMem("tail.gpumemTick"); mc2::gpumem::tick(static_cast<unsigned long>(g_mc2FrameCounter.load(std::memory_order_relaxed))); }   // VRAM.Process.MB plot beside the frame marks

        {
            ZoneScopedN("Frame.ExitCheck");
            mc2_hitch2::Scope hitchExit("tail.exitCheck");
            const bool exitRequested = gosExitGameOS();
            g_exit |= exitRequested;
        }

		const double dt = timing_math::ticks_to_ms_fractional(
			SDL_GetPerformanceCounter() - frameClockStart, SDL_GetPerformanceFrequency());
		if (mc2::warmup::warming()) {
			if (mc2::warmup::g_skipLoadFrame) mc2::warmup::g_t0 = SDL_GetPerformanceCounter();   // the load frame's own tail is not warm-up time: the wall cap counts the warm frames only
			const double wallMs = 1000.0 * static_cast<double>(SDL_GetPerformanceCounter() - mc2::warmup::g_t0) / static_cast<double>(SDL_GetPerformanceFrequency());
			const bool hadOverlay = mc2::warmup::g_overlay != nullptr;
			const bool drew = !g_sdl_window || (SDL_GetWindowFlags(g_sdl_window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) == 0;   // a minimized window presents nothing
			if (mc2::warmup::frameDone(dt, wallMs / 1000.0, drew)) {
				if (mc2_diag::tagRequested("WARMUP")) mc2::fmt::print_out("[WARMUP v1] frames={} last_ms={:.2f} best_ms={:.2f} wall_ms={:.1f} overlay={}\n", mc2::warmup::g_frames, mc2::warmup::g_lastMs, mc2::warmup::g_frames ? mc2::warmup::g_minMs : 0.0, wallMs, hadOverlay ? 1 : 0);
				mc2::warmup::finish();
				warmupProbe("finish");
				mc2::gpumem::logMission("mission_start");
			}
		}
		// S9D: pin the per-frame animation clock too. frameRate feeds
		// frameLength (= 1/frameRate) in mechcmd2.cpp, which drives ALL mech /
		// object / GOSFX motion and animation deltas. Without this, fixing
		// scenarioTime alone leaves animation phase tied to variable fps.
		// Single cached bool check; OFF path keeps the wall-clock frameRate.
		if (SmokeMode::fixedTimestepEnabled())
			frameRate = 30.0f;
		else
			frameRate = dt ? (1000.0f / static_cast<float>(dt)) : 0.0f;
        graphics::end_frame_phases(static_cast<uint64_t>(dt), g_mc2FrameCounter.load(std::memory_order_relaxed), mc2vk::present_thread::enabled(),
                                   mc2vk::present_thread::presentParked());
        if (s_focusMeter.frame(SDL_GetTicks(), static_cast<uint64_t>(dt), mc2vk::present_thread::lastPresentedMs())) {
            const auto& f = s_focusMeter;   // stdout is NUL in normal play: the trace event is the owner-session record
            mc2::fmt::print_out("[FOCUS v1] regain_ms={} first_present_ms={} worst_frame_ms={} settle_frames={} away_ms={}\n",
                f.regainMs, f.firstPresentMs, f.worstFrameMs, f.frames, f.awayMs);
            char focusData[160];
            mc2::fmt::to_buf(focusData, "{{\"regain_ms\":{},\"first_present_ms\":{},\"worst_frame_ms\":{},\"settle_frames\":{},\"away_ms\":{}}}",
                f.regainMs, f.firstPresentMs, f.worstFrameMs, f.frames, f.awayMs);
            mc2_diag::writeEvent("FOCUS", 1, g_mc2FrameCounter.load(std::memory_order_relaxed), focusData);
        }
        if (mc2::perfreadout::mode() != mc2::perfreadout::Off) {   // Performance readout: CPU = the frame minus the present/cap wait when the hitch trace splits it
            const double frameMsD = static_cast<double>(dt);
            const double cpuMsD = g_mc2HitchEnabled ? std::max(0.0, frameMsD - g_mc2HitchAccum.phasePresentMs - g_mc2HitchAccum.phaseCapMs) : frameMsD;
            mc2vk::gpuprof::PassStat unusedRow[1];
            float gpuSpan = 0.f;
            mc2vk::gpuprof::snapshot(unusedRow, 0, &gpuSpan);
            mc2::perfreadout::frameTick(frameMsD, cpuMsD, gpuSpan > 0.f ? static_cast<double>(gpuSpan) : -1.0, !g_mc2HitchEnabled);
        }
        mc2_hitch::EndFrame(s_hitchFrame, static_cast<double>(dt));
        if (g_mc2HitchEnabled && g_missionReadyTrace) {
            std::println(stderr, "[MISSION_FRAME] ready_tail_ms={:.3f} frame={}",
                1000.0 * static_cast<double>(SDL_GetPerformanceCounter() - g_missionReadyTrace) /
                    static_cast<double>(SDL_GetPerformanceFrequency()), s_hitchFrame);
            g_missionReadyTrace = 0;
        }
        if (completeMissionFrame) {
            const double frameMs = 1000.0 * static_cast<double>(SDL_GetPerformanceCounter() - missionFrameStart) /
                static_cast<double>(SDL_GetPerformanceFrequency());
            const auto& a = g_mc2HitchAccum;
            std::println(stderr, "[MISSION_FRAME] index={} frame={} ms={:.3f} logic={:.3f} render={:.3f} present={:.3f} cap={:.3f} fence={:.3f}",
                ++g_missionTraceFrames, s_hitchFrame, frameMs, a.phaseLogicMs, a.phaseRenderMs,
                a.phasePresentMs, a.phaseCapMs, a.vkFence.totalMs);
        }
        ++s_hitchFrame;

        // Validation mode: record frame and check exit condition
        if (getValidateConfig().enabled) {
            validateRecordFrame(static_cast<float>(dt));
            if (validateShouldExit()) {
                validateWriteResults();
                break;
            }
        }

        // Smoke mode: timed auto-quit after durationSec seconds past mission_ready.
        if (SmokeMode::shouldQuit()) {
            SmokeMode::emitTiming("mission_quit");
            mc2::gpumem::log("run_end");   // before the summary: the GPU memory the run ended with
            SmokeMode::emitCleanSummary();
            g_exit = true;
            break;
        }
        // A headless multiplayer peer has no results screen to leave: it quits on its mission-end row.
        if (headless && mc2::net::missionOver()) { g_exit = true; break; }
    }

    begin_exit_timer();   // the first thing after the loop: the frame counter stays still from here
    mc2::platform::TimerResolution(false);

    {   // stdout/stderr are NUL in normal play: the trace file is the durable record of why the loop ended
        char why[96];
        const int n = mc2::fmt::to_buf(why, "{{\"reason\":\"{}\"}}", g_exitWhy);
        if (n > 0 && n < static_cast<int>(sizeof why)) mc2_diag::writeEvent("EXIT_REASON", 1, g_mc2FrameCounter.load(std::memory_order_relaxed), why);
        mc2_diag::flush();
    }
    crashbundle_session_close();
    mc2vk::present_thread::stop();
    if (presentJoinPending) mc2::overlap::joinTail();
    mc2::overlap::shutdownWorker();   // the sim worker is joined before engine and static teardown
    // Write validation results if game exited before frame limit
    if (getValidateConfig().enabled) {
        validateWriteResults();
    }

    mc2_object_recon::drainOnShutdown();
    projectz_shutdown();
    mc2::fmt::print_err("[SHUTDOWN] engine begin\n"); std::fflush(stderr);
    Environment.TerminateGameEngine();
    mc2::fmt::print_err("[SHUTDOWN] engine end\n"); std::fflush(stderr);
    AssetScale::shutdown();

#ifdef MC2_IMGUI
    if (!headless) GuiRuntime::Shutdown();
#endif
    // A shader compile running in the driver has to end before the device goes; on a first start that takes many seconds.
    // The window is gone meanwhile, and the hang dump waits (it still comes after 60 s).
    const graphics::HangLoadScope closing;
    if (!headless) if (SDL_Window* const w = graphics::getSDLWindow()) SDL_HideWindow(w);
    if (!headless) gos_DestroyRenderer();   // headless: process exit frees the state-only renderer
    mc2::fmt::print_err("[SHUTDOWN] renderer end\n"); std::fflush(stderr);

    // Islands, then the present path, then the shared VulkanContext: one order, shared with the editor (gos_host_vk.cpp).
    if (!headless) gos::host::shutdownVulkanBackend();
    mc2::fmt::print_err("[SHUTDOWN] vulkan end\n"); std::fflush(stderr);

    if (!headless) graphics::destroy_window(win);

    gos_DestroyAudio();   // last use of the audio device
    mc2::fmt::print_err("[SHUTDOWN] audio end\n"); std::fflush(stderr);

    // Return validation exit code if in validate mode
    if (getValidateConfig().enabled)
        return getValidateTelemetry().exitCode;

    if (mc2::net::exitStatus()) return mc2::net::exitStatus();
    return 0;
}
#endif  // !DISABLE_GAMEOS_MAIN
