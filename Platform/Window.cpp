#include "Platform/Window.hpp"
#include "Platform/Input.hpp"
#include "gos_render.h"
#include <SDL3/SDL.h>
namespace mc2::platform {
WindowRect WindowBounds(SDL_Window* window) {
    WindowRect r;
    if (window) { SDL_GetWindowPosition(window, &r.x, &r.y); SDL_GetWindowSize(window, &r.w, &r.h); }
    return r;
}
WindowRect GetWindowDisplayRect(SDL_Window* window) {
    SDL_Rect r{};
    if (window) SDL_GetDisplayBounds(SDL_GetDisplayForWindow(window), &r);
    return {r.x, r.y, r.w, r.h};
}
bool SetWindowFullscreen(SDL_Window* window, bool fullscreen) {
    return window && SDL_SetWindowFullscreen(window, fullscreen && !gos_WindowOffscreenRequested());
}
void SetWindowGrab(SDL_Window* window, bool grabbed) {
    if (!window) return;
    grabbed = grabbed && !gos_CursorCaptureForbidden(window, nullptr);
    const auto w = WindowBounds(window);
    const auto d = GetWindowDisplayRect(window);
    const SDL_Rect wr{w.x, w.y, w.w, w.h}, dr{d.x, d.y, d.w, d.h};
    grabbed = grabbed && SDL_HasRectIntersection(&wr, &dr);
    SDL_SetWindowMouseGrab(window, grabbed);
}
bool SetRelativeMouse(SDL_Window* window, bool relative) {
    if (!window) return false;
    relative = relative && !gos_CursorCaptureForbidden(window, nullptr);
    return SDL_SetWindowRelativeMouseMode(window, relative);
}
void WarpCursor(SDL_Window* window, float x, float y) {
    if (window && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) && !gos_CursorCaptureForbidden(window, nullptr)) SDL_WarpMouseInWindow(window, x, y);
}
bool CursorPosition(SDL_Window* window, float* x, float* y) {
    if (!window || !x || !y) return false;
    SDL_GetGlobalMouseState(x, y);
    const auto r = WindowBounds(window);
    *x -= r.x; *y -= r.y;
    return true;
}
void ShowCursor(bool visible) { if (visible) SDL_ShowCursor(); else SDL_HideCursor(); }
}
