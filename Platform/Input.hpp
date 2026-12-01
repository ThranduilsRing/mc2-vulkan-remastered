#pragma once
#include <cstdint>
struct SDL_Window;
namespace mc2::platform {
// SDL scancodes; native polling also supports the editor's unsubclassed child.
bool InputKeyDown(int scancode);
std::uint32_t InputMouseButtons();
bool CursorPosition(SDL_Window* window, float* x, float* y);
}
