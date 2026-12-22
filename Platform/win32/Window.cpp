#include "Platform/Window.hpp"
#include "Platform/Input.hpp"
#include <windows.h>
#include <SDL3/SDL.h>
namespace mc2::platform {
void* NativeWindowHandle(SDL_Window* window) {
    return window ? SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr) : nullptr;
}
bool WindowHung(void* handle) { return handle && IsHungAppWindow(static_cast<HWND>(handle)); }
bool WindowOwnsForeground(SDL_Window* window) {
    const auto hwnd = static_cast<HWND>(NativeWindowHandle(window));
    return hwnd && GetAncestor(hwnd, GA_ROOT) == GetForegroundWindow();
}
std::uint32_t WindowThread(void* handle) { return handle ? GetWindowThreadProcessId(static_cast<HWND>(handle), nullptr) : 0; }
void SetWindowUnattended(SDL_Window* window) {
    const auto hwnd = static_cast<HWND>(NativeWindowHandle(window));
    if (hwnd) SetWindowLongPtr(hwnd, GWL_EXSTYLE, GetWindowLongPtr(hwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
}
// SDL treats an already-fullscreen request as a no-op; retain the alt-tab repair
// without activating the window or changing its Z order.
void RepairFullscreenRect(SDL_Window* window) {
    const auto hwnd = static_cast<HWND>(NativeWindowHandle(window));
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!hwnd || !GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    RECT current{};
    const auto& r = monitor.rcMonitor;
    if (::GetWindowRect(hwnd, &current) && EqualRect(&current, &r)) return;
    NoteWindowRequest(WindowRequest::Position);
    SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
        SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
}
bool WindowCloaked(SDL_Window* window) {
    static auto get = reinterpret_cast<HRESULT (WINAPI*)(HWND, DWORD, PVOID, DWORD)>(
        [] { HMODULE m = LoadLibraryW(L"dwmapi.dll"); return m ? GetProcAddress(m, "DwmGetWindowAttribute") : nullptr; }());
    DWORD value = 0;
    const auto hwnd = static_cast<HWND>(NativeWindowHandle(window));
    return get && hwnd && SUCCEEDED(get(hwnd, 14, &value, sizeof value)) && value != 0;
}

bool InputKeyDown(int scancode) {
    if (SDL_GetKeyboardFocus()) return SDL_GetKeyboardState(nullptr)[scancode];
    int vk = 0;
    switch (scancode) {
    case SDL_SCANCODE_LCTRL: vk = VK_LCONTROL; break;
    case SDL_SCANCODE_RCTRL: vk = VK_RCONTROL; break;
    case SDL_SCANCODE_LSHIFT: vk = VK_LSHIFT; break;
    case SDL_SCANCODE_RSHIFT: vk = VK_RSHIFT; break;
    case SDL_SCANCODE_LALT: vk = VK_LMENU; break;
    case SDL_SCANCODE_RALT: vk = VK_RMENU; break;
    case SDL_SCANCODE_F: vk = 'F'; break;
    case SDL_SCANCODE_G: vk = 'G'; break;
    case SDL_SCANCODE_GRAVE: vk = VK_OEM_3; break;
    default: return SDL_GetKeyboardState(nullptr)[scancode];
    }
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}
std::uint32_t InputMouseButtons() {
    if (SDL_GetMouseFocus()) return SDL_GetMouseState(nullptr, nullptr);
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    const int keys[] = {swapped ? VK_RBUTTON : VK_LBUTTON, VK_MBUTTON, swapped ? VK_LBUTTON : VK_RBUTTON, VK_XBUTTON1, VK_XBUTTON2};
    std::uint32_t buttons = 0;
    for (int i = 0; i < 5; ++i) if (GetAsyncKeyState(keys[i]) & 0x8000) buttons |= SDL_BUTTON_MASK(i + 1);
    return buttons;
}
}

void mc2::platform::ServiceSentMessages()
{
    // Service sent messages while leaving posted input queued for SDL.
    MSG message;
    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
}


namespace mc2::platform {
bool PostWindowCommand(SDL_Window* window, unsigned command)
{
    const auto hwnd = static_cast<HWND>(NativeWindowHandle(window));
    if (!hwnd) return false;
    auto parent = ::GetParent(hwnd);
    if (!parent) parent = ::GetAncestor(hwnd, GA_ROOT);
    return ::PostMessage(parent, WM_COMMAND, command, 0) != 0;
}

bool ResizeTopLevelWindow(SDL_Window* window, int width, int height)
{
    const auto hwnd = static_cast<HWND>(NativeWindowHandle(window));
    if (!hwnd) return false;
    NoteWindowRequest(WindowRequest::Size);
    return ::SetWindowPos(::GetAncestor(hwnd, GA_ROOT), nullptr, 0, 0, width, height,
                          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != 0;
}
}
