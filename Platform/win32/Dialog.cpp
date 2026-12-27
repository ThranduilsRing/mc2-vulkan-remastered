#include "Platform/Dialog.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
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
    // The text is UTF-8 (it can name a profile folder with non-ASCII characters): show it through the wide API.
    const char* utf8 = static_cast<const char*>(text);
    const int wideCount = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    std::wstring wide(wideCount > 0 ? static_cast<size_t>(wideCount) : 0, L'\0');
    if (wideCount > 0) MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide.data(), wideCount);
    if (wideCount > 0)
        MessageBoxW(nullptr, wide.c_str(), L"MechCommander 2", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    else
        MessageBoxA(nullptr, utf8, "MechCommander 2", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    return 0;
}
}  // namespace

void PostStallNotice(const char* staticText) {
    // A modal dialog on the transport thread would hold up delivery of the disconnect.
    auto notify = [](LPVOID text) -> DWORD {
        MessageBoxA(nullptr, static_cast<const char*>(text), "MechCommander 2", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        return 0;
    };
    if (HANDLE thread = CreateThread(nullptr, 0, notify, const_cast<char*>(staticText), 0, nullptr))
        CloseHandle(thread);
}

void ShowNativeFatalDialog(const char* text) {
    EnumWindows(hideOwnWindow, 0);
    if (HANDLE thread = CreateThread(nullptr, 0, fatalMessageThread, const_cast<char*>(text), 0, nullptr)) {
        WaitForSingleObject(thread, 60000);
        CloseHandle(thread);
    }
}
}
