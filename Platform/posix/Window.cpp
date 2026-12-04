#include "Platform/Window.hpp"
#include "Platform/Input.hpp"
#include <SDL3/SDL.h>
namespace mc2::platform {
void* NativeWindowHandle(SDL_Window*) { return nullptr; }
bool WindowHung(void*) { return false; }
std::uint32_t WindowThread(void*) { return 0; }
void SetWindowUnattended(SDL_Window*) {}
void RepairFullscreenRect(SDL_Window*) {}
bool WindowCloaked(SDL_Window*) { return false; }
bool WindowOwnsForeground(SDL_Window* window) { return window && SDL_GetKeyboardFocus() == window; }
bool InputKeyDown(int scancode) { return SDL_GetKeyboardState(nullptr)[scancode]; }
std::uint32_t InputMouseButtons() { return SDL_GetMouseState(nullptr, nullptr); }
}

void mc2::platform::ServiceSentMessages() {}


namespace mc2::platform {
bool PostWindowCommand(SDL_Window*, unsigned) { return false; }
bool ResizeTopLevelWindow(SDL_Window*, int, int) { return false; }
}
