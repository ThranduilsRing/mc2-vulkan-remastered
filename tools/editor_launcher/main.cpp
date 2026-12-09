// "Mission Editor.exe" as shipped: opens the in-game editor (mc2.exe --editor) from this folder. The release cut builds it from the
// release commit every time, so the editor entry is always as current as the game beside it.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>
#include "build_fingerprint.h"
#include "Gates/gate_name.h"

// scripts/check_release_editor.py looks for these two literals in the exe bytes: the build fingerprint (same commit as mc2.exe) and the
// marker that tells this launcher apart from the legacy standalone editor binary.
static const char kBuildFingerprint[] = MC2_BUILD_FP_LITERAL;
static const char kLauncherMarker[] = "MC2EDITORLAUNCHER1";
// The harness (scripts/smoke_lib/exe_guard.py) refuses to start an exe that does not carry this gate name, because only such an exe
// can be kept off the owner's screen. The launcher has no window of its own: it hands the setting to the game through the environment
// it inherits and gives the game the show state it was started with, so a hidden or minimized launch stays hidden or minimized.
static const char* const kOffscreenGate = mc2::gate::name<"MC2_WINDOW_OFFSCREEN">();
static const char* volatile g_keep[] = {kBuildFingerprint, kLauncherMarker, kOffscreenGate};   // volatile: the optimizer may not drop the literals

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    wchar_t self[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, self, static_cast<DWORD>(sizeof self / sizeof self[0]));
    std::wstring dir(self, n);
    const size_t slash = dir.find_last_of(L"\\/");
    dir = slash == std::wstring::npos ? L"." : dir.substr(0, slash);
    const std::wstring game = dir + L"\\mc2.exe";
    if (GetFileAttributesW(game.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::wstring msg = L"The game was not found next to the Mission Editor launcher:\n" + game +
            L"\n\nKeep Mission Editor.exe in the game folder, beside mc2.exe.";
        MessageBoxW(nullptr, msg.c_str(), L"MechCommander 2 Mission Editor", MB_OK | MB_ICONERROR);
        return g_keep[0][0] && g_keep[1][0] && g_keep[2][0] ? 2 : 3;
    }
    // Everything the player typed after this exe's own name goes on to the game after --editor.
    const wchar_t* tail = GetCommandLineW();
    if (*tail == L'"') { ++tail; while (*tail && *tail != L'"') ++tail; if (*tail) ++tail; }
    else while (*tail && *tail != L' ' && *tail != L'\t') ++tail;
    std::wstring cmd = L"\"" + game + L"\" --editor" + tail;
    STARTUPINFOW own = {sizeof own};
    GetStartupInfoW(&own);
    STARTUPINFOW si = {sizeof si};
    if (own.dwFlags & STARTF_USESHOWWINDOW) { si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = own.wShowWindow; }
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(game.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi)) {
        std::wstring msg = L"Could not start " + game + L" (error " + std::to_wstring(GetLastError()) + L").";
        MessageBoxW(nullptr, msg.c_str(), L"MechCommander 2 Mission Editor", MB_OK | MB_ICONERROR);
        return 1;
    }
    // A test harness starts this exe and ends it by pid; the editor is the thing it launched. Own the editor in a job that dies with
    // this launcher, and wait for it, so the process the harness holds is the whole editor session and a hung editor is never orphaned.
    // A job that cannot be made or joined only costs that guarantee: the editor still runs.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) AssignProcessToJobObject(job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    if (!GetExitCodeProcess(pi.hProcess, &code)) code = 0;
    CloseHandle(pi.hProcess);
    if (job) CloseHandle(job);
    return static_cast<int>(code);
}
