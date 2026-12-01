#include "Platform/Dialog.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
namespace mc2::platform {
namespace {
// The game window may be exclusive fullscreen: a message box behind it is invisible and the process looks hung.
BOOL CALLBACK hideOwnWindow(HWND hwnd, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd)) ShowWindowAsync(hwnd, SW_HIDE);   // async: the owning thread may be the one stuck
    return TRUE;
}
DWORD WINAPI fatalMessageThread(LPVOID text) {
    MessageBoxA(nullptr, static_cast<const char*>(text), "MechCommander 2",
                MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    return 0;
}
}  // namespace

void ShowNativeFatalDialog(const char* text) {
    EnumWindows(hideOwnWindow, 0);
    if (HANDLE thread = CreateThread(nullptr, 0, fatalMessageThread, const_cast<char*>(text), 0, nullptr)) {
        WaitForSingleObject(thread, 60000);
        CloseHandle(thread);
    }
}
}
