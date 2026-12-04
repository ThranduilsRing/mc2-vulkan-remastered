#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_thread.h>
#include <windows.h>
#include <timeapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <process.h>
#include <cstdlib>
#include <memory>
#include <thread>
#include "../Clock.hpp"
#include "../Crash.hpp"
#include "../Thread.hpp"
#include "../Memory.hpp"
#include "../Process.hpp"
namespace mc2::platform {
std::uint64_t Counter() { return SDL_GetPerformanceCounter(); }
std::uint64_t CounterFrequency() { return SDL_GetPerformanceFrequency(); }
void SleepNanoseconds(unsigned int ns) { Sleep(ns / 1000000); }
void TimerResolution(bool enabled) { if (enabled) timeBeginPeriod(1); else timeEndPeriod(1); }
void SleepUntilPrecise(std::chrono::steady_clock::time_point due) {
    struct Timer {
        HANDLE value = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        ~Timer() { if (value) CloseHandle(value); }
    };
    static thread_local Timer timer;
    constexpr auto spin = std::chrono::microseconds(300);
    const auto now = std::chrono::steady_clock::now();
    if (due - now > spin) {
        if (timer.value) {
            LARGE_INTEGER t;
            t.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(due - spin - now).count() / 100;
            if (SetWaitableTimerEx(timer.value, &t, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(timer.value, INFINITE);
        } else std::this_thread::sleep_until(due - spin);
    }
    while (std::chrono::steady_clock::now() < due) YieldProcessor();
}
namespace {
int SDLCALL threadEntry(void* p) {
    auto entry = *static_cast<void (**)()>(p);
    delete static_cast<void (**)()>(p);
    entry(); return 0;
}
}
void* StartThread(void (*entry)(), std::size_t stackBytes) {
    auto arg = std::make_unique<void (*)()>(entry);
    const auto props = SDL_CreateProperties();
    if (!props ||
        !SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER,
                                 reinterpret_cast<void*>(threadEntry)) ||
        !SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_USERDATA_POINTER, arg.get()) ||
        !SDL_SetNumberProperty(props, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, stackBytes))
        std::abort();
    auto* handle = SDL_CreateThreadWithProperties(props);
    SDL_DestroyProperties(props);
    if (!handle) std::abort();
    arg.release();
    return handle;
}
void JoinThread(void* t) { if (t) SDL_WaitThread(static_cast<SDL_Thread*>(t), nullptr); }
void DetachThread(void* t) { if (t) SDL_DetachThread(static_cast<SDL_Thread*>(t)); }
void GuardThreadStack() { ULONG reserve = 64 * 1024; SetThreadStackGuarantee(&reserve); }
void BackgroundThread() { SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN); }
void LowestThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST); }
std::uint32_t CurrentThreadId() { return static_cast<std::uint32_t>(SDL_GetCurrentThreadID()); }
bool DebuggerAttached() { return IsDebuggerPresent() != FALSE; }
ProcessMemory QueryProcessMemory() {
    PROCESS_MEMORY_COUNTERS p{}; p.cb = sizeof(p);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p))) return {};
    return {p.WorkingSetSize, p.PeakWorkingSetSize, p.PagefileUsage, p.PageFaultCount};
}
CpuSample SampleCpu() {
    FILETIME i{}, k{}, u{}, c{}, e{}, sk{}, su{};
    auto q = [](const FILETIME& f) { return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    CpuSample s;
    if (GetSystemTimes(&i, &k, &u)) { s.idle = q(i); s.total = q(k) + q(u); }
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &sk, &su)) s.self = q(sk) + q(su);
    return s;
}
std::optional<int> OtherGameProcesses() {
    int n = 0;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return std::nullopt;
    PROCESSENTRY32W pe{}; pe.dwSize = sizeof pe;
    const DWORD self = GetCurrentProcessId();
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (pe.th32ProcessID != self && _wcsicmp(pe.szExeFile, L"mc2.exe") == 0) ++n;
    CloseHandle(snap); return n;
}
[[noreturn]] void ExitImmediately(std::uint32_t code) { TerminateProcess(GetCurrentProcess(), code); std::_Exit(static_cast<int>(code)); }
void OpenFolder(const wchar_t* path) { ShellExecuteW(nullptr, L"open", path, nullptr, nullptr, SW_SHOWNORMAL); }
}

namespace mc2::platform { [[noreturn]] void RaiseFatalVerification() { RaiseException(0xE0564631, EXCEPTION_NONCONTINUABLE, 0, nullptr); ExitImmediately(0xE0564631); } }

namespace mc2::platform {
namespace {
std::wstring wide(const std::string& value) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
    if (!n) return {};
    std::wstring result(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, result.data(), n);
    result.pop_back(); return result;
}
std::wstring quote(const std::wstring& value) {
    if (!value.empty() && value.find_first_of(L" \t\n\v\"") == std::wstring::npos) return value;
    std::wstring out = L"\"";
    unsigned slashes = 0;
    for (wchar_t c : value) {
        if (c == L'\\') { ++slashes; continue; }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0; out += c;
    }
    out.append(slashes * 2, L'\\'); out += L'"'; return out;
}
}
ChildProcess::Handle::~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
ChildProcess SpawnBackground(const std::vector<std::string>& args, const char* log, bool idle, bool managed) {
    if (args.empty()) return {nullptr, nullptr, ERROR_INVALID_PARAMETER};
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    ChildProcess::Handle output(CreateFileW(wide(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (output.value == INVALID_HANDLE_VALUE) return {nullptr, nullptr, static_cast<int>(GetLastError())};
    ChildProcess::Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = output.value; si.hStdError = output.value; si.hStdInput = input.value;
    PROCESS_INFORMATION pi{};
    ChildProcess::Handle job(managed ? CreateJobObjectW(nullptr, nullptr) : nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{}; limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    bool ready = !managed || (job.value && SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)));
    std::wstring cmd;
    for (const auto& arg : args) { if (!cmd.empty()) cmd += L' '; cmd += quote(wide(arg)); }
    // background-launch: redirected trusted tool, no console; managed children cannot escape their job during startup.
    bool ok = ready && CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | (idle ? IDLE_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS) | (managed ? CREATE_SUSPENDED : 0), nullptr, nullptr, &si, &pi);
    int error = ok ? 0 : static_cast<int>(GetLastError());
    if (ok && managed) {
        if (!AssignProcessToJobObject(job.value, pi.hProcess)) {
            error = static_cast<int>(GetLastError()); TerminateProcess(pi.hProcess, error); CloseHandle(pi.hProcess); ok = false;
        } else ResumeThread(pi.hThread);
    }
    if (pi.hThread) CloseHandle(pi.hThread);
    if (!ok) return {nullptr, nullptr, error};
    return {pi.hProcess, job.release(), 0};
}
std::optional<int> PollProcess(ChildProcess& child, unsigned timeoutMs) {
    if (!child.process || WaitForSingleObject(child.process, timeoutMs) != WAIT_OBJECT_0) return {};
    DWORD code = 1; GetExitCodeProcess(child.process, &code);
    CloseHandle(child.process); if (child.job) CloseHandle(child.job);
    child = {}; return static_cast<int>(code);
}
void CancelProcess(ChildProcess& child) {
    if (child.job) CloseHandle(child.job);
    else if (child.process) TerminateProcess(child.process, 1);
    if (child.process) CloseHandle(child.process);
    child = {};
}
}
