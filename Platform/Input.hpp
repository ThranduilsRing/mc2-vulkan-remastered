#pragma once
#include <cstdint>
struct SDL_Window;
struct SDL_Cursor;
namespace mc2::platform {
// SDL scancodes; native polling also supports the editor's unsubclassed child.
bool InputKeyDown(int scancode);
enum class Key { LeftCtrl, RightCtrl, LeftShift, RightShift, LeftAlt, RightAlt, F, G, Grave, F6, F7, F8, Space };
int ScanCode(Key key);
SDL_Cursor* CreateColorCursor(int width, int height, void* rgba, int hotX, int hotY, const char** error);
void DestroyCursor(SDL_Cursor* cursor);
std::uint32_t InputMouseButtons();
bool CursorPosition(SDL_Window* window, float* x, float* y);
}
