// mc2_updater.exe --game DIR --zip FILE --version X.Y.Z --wait-pid N --restart
// Started by the game (1559) from its copy in <game>/.mc2-update/<version>/ after the download was checked. One small window with a progress
// bar, no console, no DLL of ours (static runtime, zlib built in). Never asks for administrator rights. See apply.h for the steps.
#include "apply.h"
#include <shellapi.h>
#include <tlhelp32.h>
#include <atomic>
#include <iterator>
#include <mutex>

namespace {
namespace up = mc2::updater;
namespace fs = std::filesystem;

constexpr const wchar_t* releasePage = L"https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases";
constexpr COLORREF background = RGB(20, 22, 18), amber = RGB(198, 102, 0), track = RGB(52, 50, 42), textColour = RGB(214, 196, 150);

std::atomic<double> part{0};
std::mutex textMutex;
std::wstring statusText = L"Waiting for the game to close";
HWND window = nullptr;

std::wstring wide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}
std::string narrow(std::wstring_view s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}
void say(const std::wstring& text) {
    { std::lock_guard lk(textMutex); statusText = text; }
    if (window) InvalidateRect(window, nullptr, FALSE);
}
bool ask(const wchar_t* text) { return MessageBoxW(window, text, L"MechCommander 2 update", MB_RETRYCANCEL | MB_ICONINFORMATION) == IDRETRY; }

fs::path imageOf(HANDLE process) {
    wchar_t buf[32768];
    DWORD n = static_cast<DWORD>(std::size(buf));
    if (!QueryFullProcessImageNameW(process, 0, buf, &n)) return {};
    return fs::path(std::wstring(buf, n));
}
bool samePath(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::equivalent(a, b, ec)) return true;
    return CompareStringOrdinal(a.lexically_normal().c_str(), -1, b.lexically_normal().c_str(), -1, TRUE) == CSTR_EQUAL;
}

// The game of --wait-pid, by its number and its exe path (a reused number belongs to another program: then the game has ended).
bool waitForGame(int pid, const fs::path& game) {
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h) return true;
    if (!samePath(imageOf(h), game / "mc2.exe")) { CloseHandle(h); return true; }
    bool ended = true;
    while (WaitForSingleObject(h, 60000) != WAIT_OBJECT_0) {
        if (!ask(L"MechCommander 2 is still running. Close it, then choose Retry.")) { ended = false; break; }
    }
    CloseHandle(h);
    return ended;
}

// Another mc2.exe or the editor running from this folder: its files are open.
bool otherRunning(const fs::path& game) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    bool found = false;
    for (BOOL more = Process32FirstW(snap, &e); more && !found; more = Process32NextW(snap, &e)) {
        if (e.th32ProcessID == GetCurrentProcessId()) continue;
        if (CompareStringOrdinal(e.szExeFile, -1, L"mc2.exe", -1, TRUE) != CSTR_EQUAL && CompareStringOrdinal(e.szExeFile, -1, L"Mission Editor.exe", -1, TRUE) != CSTR_EQUAL) continue;
        if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID)) {
            found = samePath(imageOf(h).parent_path(), game);
            CloseHandle(h);
        }
    }
    CloseHandle(snap);
    return found;
}

bool folderWritable(const fs::path& game) {
    const auto probe = game / ".mc2-update" / "write.probe";
    std::error_code ec;
    fs::create_directories(probe.parent_path(), ec);
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    // the game folder itself: a file of ours beside mc2.exe, removed at once
    const auto beside = game / ".mc2-write.probe";
    h = CreateFileW(beside.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

struct Args {
    fs::path game, zip;
    std::string version;
    int pid = 0;
    bool restart = false, undo = false;
};
bool parseArgs(Args& a) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring k = argv[i];
        const bool hasValue = i + 1 < argc;
        if (k == L"--game" && hasValue) a.game = fs::path(argv[++i]).lexically_normal();
        else if (k == L"--zip" && hasValue) a.zip = argv[++i];
        else if (k == L"--version" && hasValue) a.version = narrow(argv[++i]);
        else if (k == L"--wait-pid" && hasValue) a.pid = _wtoi(argv[++i]);
        else if (k == L"--restart") a.restart = true;
        else if (k == L"--undo") a.undo = true;
        else { LocalFree(argv); return false; }
    }
    LocalFree(argv);
    return !a.game.empty() && (a.undo || !a.zip.empty()) && up::versionParts(a.version);
}

int work(const Args& a) {
    const auto end = [&](std::string_view word, const std::string& reason, const wchar_t* shown) {
        // A resumed run that stops early (the game still open, a scanner on the folder) must not hide a half-done journal: stay at applying.
        const auto j = up::readJournal(up::workFolder(a.game, a.version));
        if (up::undoKeepsDone(a.undo, j, word)) {   // nothing was changed: the update stays "done", the undo can be tried again
            up::writeState(a.game, "done", "updated to " + a.version);
            up::clearResumeTries(a.game);
            up::writeLog(a.game, "undo refused: " + reason);
            say(L"The update could not be undone. The game is as before.");
            return 1;
        }
        if (word != "done" && j && (j->unfinished() || j->undoCut() || (j->committed && !j->finished))) word = "applying";
        up::writeState(a.game, word, word == "applying" ? "version " + a.version : reason);   // applying always names its version (resumeCommand)
        if (word != "applying") up::clearResumeTries(a.game);   // the game counts its restarts of this helper; an end that is no stop resets it
        up::writeLog(a.game, std::string(word) + ": " + reason);
        say(shown);
        return word == "done" ? 0 : 1;
    };
    // One helper per game folder: the game does not start a second one while this lock exists (a second start of the game during the wait).
    static HANDLE lock = CreateMutexW(nullptr, FALSE, up::lockName(L"updater", a.game).c_str());
    if (lock && GetLastError() == ERROR_ALREADY_EXISTS) { up::writeLog(a.game, "another helper runs for this folder"); return 1; }
    up::writeLog(a.game, "start version " + a.version);
    // "applying" is written at once, while the lock exists: a game started from now on sees a live helper with a state that is not an end
    // and does not start (gameosmain.cpp resumeStoppedUpdate). Every end below writes its own word over it.
    const bool resumed = up::priorApplying(a.game, a.version);   // an earlier helper of this version was cut off
    if (!up::writeState(a.game, "applying", "version " + a.version)) return end("failed", "state.txt cannot be written", L"The update was not started. The game is as before.");
    if (!waitForGame(a.pid, a.game)) return end("failed", "the game was not closed", L"The update was not started.");
    while (otherRunning(a.game)) {
        if (!ask(L"Another MechCommander 2 or the Mission Editor runs from this folder. Close it, then choose Retry."))
            return end("failed", "another mc2.exe or the editor was running", L"The update was not started.");
    }
    if (!folderWritable(a.game)) {
        ShellExecuteW(nullptr, L"open", releasePage, nullptr, nullptr, SW_SHOWNORMAL);
        return end("failed", "the game folder cannot be written", L"The game folder cannot be written. Get the update from the release page.");
    }
    up::Options o;
    o.game = a.game;
    o.zip = a.zip;
    o.version = a.version;
    o.resumed = resumed;
    o.progress = [](double p, const std::string& text) { part = p; say(wide(text)); };
    const auto r = a.undo ? up::undoCommitted(o) : up::apply(o);
    int code = 1;
    switch (r.result) {
    case up::Result::Done: code = end("done", r.reason, L"Done. The game starts again."); break;
    case up::Result::RolledBack: code = end("rolledback", r.reason, L"The update was undone. The game is as before."); break;
    default: {
        // A journal that is begun but not closed: the game folder may be half way. Stay at applying so the next start of the game
        // starts this helper again to finish or undo it.
        const auto j = up::readJournal(up::workFolder(a.game, a.version));
        if (j && (j->unfinished() || j->undoCut() || (j->committed && !j->finished))) {   // committed but the factory record failed: the folder is new, the game finishes it
            up::writeState(a.game, "applying", "version " + a.version);
            up::writeLog(a.game, "unfinished: " + r.reason);
            say(L"The update stopped half way. Start the game again to finish it.");
            code = 1;
        } else {
            // state.txt may not be writable on a full disk: this window is the sure place for the sentence
            const bool diskFull = r.reason == up::kCannotWrite;
            code = end("failed", r.reason, diskFull ? wide(std::string("The update failed: ") + up::kCannotWrite + ". The game is as before.").c_str()
                                                    : L"The update failed. The game is as before.");
        }
        break;
    }
    }
    if (a.restart && (r.result == up::Result::Done || r.result == up::Result::RolledBack) && !up::startGame(a.game)) {
        const DWORD error = GetLastError();
        up::writeLog(a.game, "restart failed: error " + std::to_string(error));
        const wchar_t* text = L"The game could not be started again. Start mc2.exe from the game folder yourself.";
        say(text);
        MessageBoxW(window, text, L"MechCommander 2 update", MB_OK | MB_ICONWARNING);
    }
    return code;
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_TIMER: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_CLOSE: return 0;   // not while files move; the window closes itself when done
    case WM_APP: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HBRUSH bg = CreateSolidBrush(background), tr = CreateSolidBrush(track), fill = CreateSolidBrush(amber);
        FillRect(dc, &rc, bg);
        std::wstring text;
        { std::lock_guard lk(textMutex); text = statusText; }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, textColour);
        RECT t{16, 14, rc.right - 16, 40};
        DrawTextW(dc, text.c_str(), -1, &t, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT bar{16, 50, rc.right - 16, 70};
        FillRect(dc, &bar, tr);
        RECT done = bar;
        done.right = bar.left + static_cast<LONG>((bar.right - bar.left) * std::clamp(part.load(), 0.0, 1.0));
        FillRect(dc, &done, fill);
        DeleteObject(bg);
        DeleteObject(tr);
        DeleteObject(fill);
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, w, l);
}
}   // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    Args a;
    if (!parseArgs(a)) {
        MessageBoxW(nullptr, L"mc2_updater is started by the game.", L"MechCommander 2 update", MB_OK | MB_ICONINFORMATION);
        return 2;
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"Mc2Updater";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    RECT r{0, 0, 460, 88};
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    window = CreateWindowExW(0, wc.lpszClassName, L"MechCommander 2 update", WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT,
                             r.right - r.left, r.bottom - r.top, nullptr, nullptr, instance, nullptr);
    ShowWindow(window, show);
    SetTimer(window, 1, 100, nullptr);
    int code = 1;
    std::thread worker([&] {
        // What still gets through is logged and the state stays as it is (applying): the next start of the game resumes the helper.
        try {
            code = work(a);
        } catch (const std::exception& e) {
            up::writeLog(a.game, std::string("stopped by an error: ") + e.what() + "; the state stays, the next start tries again");
            code = 1;
        } catch (...) {
            up::writeLog(a.game, "stopped by an unknown error; the state stays, the next start tries again");
            code = 1;
        }
        Sleep(1200);   // the last line stays readable for a moment
        PostMessageW(window, WM_APP, 0, 0);
    });
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    worker.join();
    return code;
}
