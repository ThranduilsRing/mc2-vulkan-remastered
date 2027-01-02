// main: window events and key handling -- the exit request and the window-close question, the F12 picture, the developer
// keys, the event routing and the per-frame event pump. The orchestrator is in gameosmain.cpp.
#include "gameosmain_internal.h"
#include "../../code/net/runtime.h"
#include "../../code/game_editor.h"
#include "Platform/Window.hpp"
#include "Platform/GameStartup.hpp"
#include "Platform/FileSystem.hpp"
#include "gos_gamepad.h"
#include "gos_joystick.h"
#include "gos_screenshot.h"
#include "gos_static_prop_killswitch.h"
#include "gameos_debug_keys.h"
#include "player_screenshot.h"
#include "engine_present_vk.h"
#include "../../GuiRuntime/GuiRuntime.h"
#ifdef MC2_IMGUI
#include "imgui_impl_sdl3.h"
#endif
#include "mc2fmt.h"
#include "utils/mc2log.h"
#include <array>
#include <ctime>
#include <filesystem>
#include <utility>

std::string_view g_exitWhy = "game_request";   // first requester wins; written once as the EXIT_REASON trace event when the frame loop ends
static void request_exit(std::string_view why) { if (!g_exit) g_exitWhy = why; g_exit = true; }
bool mc2_deferWindowClose(std::string_view why);   // code/logistics.cpp: the result pages of a win ask BACK / EXIT first
static bool g_windowCloseSeen{};   // SDL sends WINDOW_CLOSE_REQUESTED before QUIT for an X click or Alt+F4; a signal (kill, Ctrl+C, logout) sends QUIT alone
// Only a close the player asked for may wait for an answer; a signal must still end the game, so the shutdown saves the win.
static void request_window_close(std::string_view why, bool askedByPlayer = true)
{
    if (!game_editor::confirmWindowClose(why) && !(askedByPlayer && mc2_deferWindowClose(why)))
        request_exit(why);
}
bool g_focus_lost{};   // set while the window is unfocused
mc2::focus::RegainMeter s_focusMeter;   // [FOCUS v1]: alt-tab back -> first frame, first present, worst settle frame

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
