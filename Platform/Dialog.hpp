#pragma once
#include <atomic>
namespace mc2::platform {
// Process-lifetime opens the [HEADLESS v1] line reports; a tracked site adds one when it succeeds.
inline std::atomic<int> g_windowsOpened{0}, g_devicesOpened{0}, g_audioOpened{0};
void PickSaveFile(const char* startDirectory, void (*picked)(const char* path));
// Native save-as dialog (same filter as PickSaveFile); the system dialog asks before replacing a file. picked gets null on cancel.
void PickSaveTarget(const char* startDirectory, const char* suggestedName, void (*picked)(const char* path));
void PickFolder(const char* startDirectory, void (*picked)(const char* path));
// Legacy callers pass SDK button/icon values; the implementation translates to SDL.
int ShowDialog(const char* text, const char* title, unsigned type);
// Bounded fatal UI, including hiding this process's fullscreen windows on Windows.
void ShowFatalDialog(const char* text, bool unattended);
#ifdef _WIN32
// The game window may have stopped pumping. The message must outlive the notification thread.
void PostStallNotice(const char* staticText);
#endif
}
