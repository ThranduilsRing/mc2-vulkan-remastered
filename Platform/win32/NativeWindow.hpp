#pragma once
#include <windows.h>
#include <SDL3/SDL.h>

namespace mc2::platform {
inline HWND NativeWindow(SDL_Window* window) {
    return window ? static_cast<HWND>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr)) : nullptr;
}
}
