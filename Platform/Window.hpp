#pragma once
#include <cstdint>
#include "Platform/WindowCounters.hpp"
struct SDL_Window;
namespace mc2::platform {
struct WindowRect { int x = 0, y = 0, w = 0, h = 0; };
void* NativeWindowHandle(SDL_Window* window);
bool WindowHung(void* handle);
std::uint32_t WindowThread(void* handle);
void SetWindowUnattended(SDL_Window* window);
void RepairFullscreenRect(SDL_Window* window);
bool WindowCloaked(SDL_Window* window);
bool WindowOwnsForeground(SDL_Window* window);
WindowRect WindowBounds(SDL_Window* window);
WindowRect GetWindowDisplayRect(SDL_Window* window);
bool SetWindowFullscreen(SDL_Window* window, bool fullscreen);
void SetWindowGrab(SDL_Window* window, bool grabbed);
bool SetRelativeMouse(SDL_Window* window, bool relative);
void WarpCursor(SDL_Window* window, float x, float y);
void ShowCursor(bool visible);
void NoteWindowRequest(WindowRequest kind);
WindowRequestCounts WindowRequestSnapshot();
void ServiceSentMessages();
bool PostWindowCommand(SDL_Window* window, unsigned command);
bool ResizeTopLevelWindow(SDL_Window* window, int width, int height);
}
