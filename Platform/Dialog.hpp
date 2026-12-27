#pragma once
namespace mc2::platform {
void PickSaveFile(const char* startDirectory, void (*picked)(const char* path));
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
