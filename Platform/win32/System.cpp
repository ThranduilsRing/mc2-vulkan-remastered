#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_thread.h>
#include <SDL3/SDL_time.h>
#include <windows.h>
#include <timeapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <process.h>
#include <cstdlib>
#include <cstddef>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <malloc.h>
#include <thread>
#include <vector>
#include "../DurableReplace.hpp"
#include "../Clock.hpp"
#include "../Crash.hpp"
#include "../FileSystem.hpp"
#include "../Thread.hpp"
#include "../Memory.hpp"
#include "../Process.hpp"
#include "../../mclib/abl_callback_address.h"
namespace mc2::platform {
bool SupportsShaderHotReload() { return true; }

void* AllocateAlignedCrt(std::size_t size, std::size_t alignment) { return _aligned_malloc(size, alignment); }
void FreeAlignedCrt(void* ptr) { _aligned_free(ptr); }
std::size_t CrtAllocationSize(void* ptr) { return _msize(ptr); }

bool EmitNativeDebugText(const char* text) noexcept
{
    OutputDebugStringA(text);
    return true;
}

bool EmitNativeDebugText(std::string_view text) noexcept
{
    char buf[1024];
    while (!text.empty()) {
        const auto count = std::min(text.size(), sizeof(buf) - 1);
        std::memcpy(buf, text.data(), count);
        buf[count] = '\0';
        OutputDebugStringA(buf);
        text.remove_prefix(count);
    }
    return true;
}

namespace {
std::vector<AblCodeRange> LoadedImageCodeRanges()
{
    std::vector<AblCodeRange> ranges;
    // The exe's own image: registered callbacks are game code linked into it, and its
    // handle cannot fail or go away, unlike a walk over the loader list.
    const HMODULE module = GetModuleHandleW(nullptr);
    MODULEINFO info{};
    if (!module || !GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info)) || !info.lpBaseOfDll || !info.SizeOfImage) return ranges;
    const auto base = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
    const auto imageSize = static_cast<std::uintptr_t>(info.SizeOfImage);
    if (imageSize < sizeof(IMAGE_DOS_HEADER)) return ranges;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) return ranges;
    const auto ntOffset = static_cast<std::uintptr_t>(dos->e_lfanew);
    if (ntOffset > imageSize || imageSize - ntOffset < sizeof(IMAGE_NT_HEADERS)) return ranges;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + ntOffset);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return ranges;
    const auto& file = nt->FileHeader;
    const auto optionalSize = static_cast<std::uintptr_t>(file.SizeOfOptionalHeader);
    if (optionalSize < sizeof(IMAGE_OPTIONAL_HEADER)) return ranges;
    const auto sectionsOffset = ntOffset + offsetof(IMAGE_NT_HEADERS, OptionalHeader) + optionalSize;
    if (sectionsOffset > imageSize || file.NumberOfSections > (imageSize - sectionsOffset) / sizeof(IMAGE_SECTION_HEADER)) return ranges;
    const auto* sections = reinterpret_cast<const IMAGE_SECTION_HEADER*>(base + sectionsOffset);
    for (unsigned i = 0; i < file.NumberOfSections; ++i) {
        const auto& section = sections[i];
        if (!(section.Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const auto offset = static_cast<std::uintptr_t>(section.VirtualAddress);
        const auto length = static_cast<std::uintptr_t>((std::max)(section.Misc.VirtualSize, section.SizeOfRawData));
        if (offset >= imageSize || length == 0 || length > imageSize - offset) continue;
        ranges.push_back({base + offset, base + offset + length});
    }
    return ranges;
}

const std::vector<AblCodeRange>& LoadedCodeRanges()
{
    static const std::vector<AblCodeRange> ranges = LoadedImageCodeRanges();
    return ranges;
}
}

bool IsBogusCallbackAddress(std::uintptr_t address)
{
    return !ablAddressInCodeRanges(address, LoadedCodeRanges());
}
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
void BelowNormalThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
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

// Same enumeration SDL_GlobDirectory runs (FindFirstFileExW over "<dir>\*", UTF-8 names, "." and ".." dropped), so the
// order matches GlobLooseFiles; type, size and file time come from the find data with SDL_GetPathInfo's rules and units.
std::vector<DirectoryEntry> ListDirectory(const char* directory)
{
    std::vector<DirectoryEntry> entries;
    std::string pattern = directory ? directory : "";
    while (!pattern.empty() && (pattern.back() == '/' || pattern.back() == '\\')) pattern.pop_back();
    const std::string base = pattern + "/";
    pattern += "\\*";
    const int wideCount = MultiByteToWideChar(CP_UTF8, 0, pattern.c_str(), -1, nullptr, 0);
    if (wideCount <= 0) return entries;
    std::wstring widePattern(static_cast<std::size_t>(wideCount), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, pattern.c_str(), -1, widePattern.data(), wideCount);

    WIN32_FIND_DATAW found;
    const HANDLE find = FindFirstFileExW(widePattern.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) return entries;
    do {
        const wchar_t* name = found.cFileName;
        if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) continue;
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, name, -1, nullptr, 0, nullptr, nullptr);
        if (bytes <= 1) continue;
        DirectoryEntry entry;
        entry.name.resize(static_cast<std::size_t>(bytes - 1));
        WideCharToMultiByte(CP_UTF8, 0, name, -1, entry.name.data(), bytes, nullptr, nullptr);
        const DWORD attributes = found.dwFileAttributes;
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
            entry.info.type = PathType::Directory;
            entry.info.size = 0;
        } else {
            entry.info.type = (attributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DEVICE)) ? PathType::Other : PathType::File; // SDL_GetPathInfo's split
            entry.info.size = (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
        }
        entry.info.modified = SDL_TimeFromWindows(found.ftLastWriteTime.dwLowDateTime, found.ftLastWriteTime.dwHighDateTime);
        // NTFS updates a directory's time in its parent's listing lazily (a child added since can be missing). Directories, which
        // are few, are queried by path so their time is the one QueryPath reports; file times in the listing are current.
        PathInfo exact{};
        if (entry.info.type == PathType::Directory && QueryPath((base + entry.name).c_str(), &exact))
            entry.info.modified = exact.modified;
        entries.push_back(std::move(entry));
    } while (FindNextFileW(find, &found));
    FindClose(find);
    return entries;
}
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
    STARTUPINFOEXW sx{}; STARTUPINFOW& si = sx.StartupInfo; si.cb = sizeof(sx); si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = output.value; si.hStdError = output.value; si.hStdInput = input.value;
    // The child inherits only its own three standard handles, not every inheritable handle the game holds open (precooked.mc2pc, paks):
    // a child that keeps one open stops a file replace of the updater and keeps a mod folder locked.
    SIZE_T listSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &listSize);
    std::vector<char> listBuffer(listSize);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(listBuffer.data());
    HANDLE inherited[2] = {input.value, output.value};   // distinct handles only; stderr is the same handle as stdout
    const bool listed = listSize && InitializeProcThreadAttributeList(list, 1, 0, &listSize);
    const bool listSet = listed && UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr, nullptr);
    sx.lpAttributeList = listSet ? list : nullptr;
    PROCESS_INFORMATION pi{};
    ChildProcess::Handle job(managed ? CreateJobObjectW(nullptr, nullptr) : nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{}; limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    bool ready = !managed || (job.value && SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)));
    std::wstring cmd;
    for (const auto& arg : args) { if (!cmd.empty()) cmd += L' '; cmd += quote(wide(arg)); }
    // background-launch: redirected trusted tool, no console; managed children cannot escape their job during startup.
    bool ok = ready && listSet && CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | (idle ? IDLE_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS) | (managed ? CREATE_SUSPENDED : 0), nullptr, nullptr, &si, &pi);
    int error = ok ? 0 : static_cast<int>(GetLastError());
    if (!ok && error == 0) error = ERROR_INVALID_PARAMETER;
    if (listed) DeleteProcThreadAttributeList(list);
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

#include "../VulkanHost.hpp"

bool mc2::platform::AllowOffscreenPresentFallback() { return false; }

void mc2::platform::LogLoadedGraphicsModules()
{
    // Inspect only modules already loaded by the process.
    std::printf("[NO_GL_RUNTIME v1] context=none opengl32_loaded=%d glew32_loaded=%d\n",
        GetModuleHandleW(L"opengl32.dll") != nullptr,
        GetModuleHandleW(L"glew32.dll") != nullptr);
    std::fflush(stdout);
}
#include "../NativeFile.hpp"
#include <chrono>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

namespace mc2::platform {

bool AppendVulkanSurfaceExtensions(std::vector<const char*>& extensions)
{
    // Windows can create the instance before starting SDL video.
    extensions.push_back("VK_KHR_surface");
    extensions.push_back("VK_KHR_win32_surface");
    return true;
}

bool RetainVulkanDriver()
{
    // An NVIDIA ICD worker can outlive vkDestroyInstance. Keep its code mapped.
    HMODULE module = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"nvoglv64.dll", &module) != 0;
}
std::filesystem::path StreamPath(const std::filesystem::path& path)
{
    const auto native = std::filesystem::absolute(path).lexically_normal().make_preferred().native();
    if (native.size() >= 248 && !native.starts_with(L"\\\\?\\"))
        return native.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + native.substr(2) : L"\\\\?\\" + native;
    return path;
}

const char* WriteStagedFile(const std::filesystem::path& requested, std::span<const unsigned char> bytes)
{
    std::filesystem::path path;
    if (!ResolveStagedDestination(requested, path)) return "file_replace";
    std::filesystem::path temporary;
    int fd = -1;
    const auto process = _getpid();
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    // A crash leaves only its own staging file; exclusive creation isolates concurrent saves.
    for (int attempt = 0; attempt < 64; ++attempt) {
        temporary = path;
        temporary += ".pending." + std::to_string(process) + "." + std::to_string(stamp) + "." + std::to_string(attempt);
        temporary = StreamPath(temporary);
        fd = _wopen(temporary.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
        if (fd >= 0 || errno != EEXIST) break;
    }
    if (fd < 0) return "file_create";
    const char* error = nullptr;
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto written = _write(fd, bytes.data() + offset, static_cast<unsigned int>(bytes.size() - offset));
        if (written <= 0) { error = "file_write"; break; }
        offset += static_cast<std::size_t>(written);
    }
    const int flushed = _commit(fd);
    const int closed = _close(fd);
    if (flushed != 0 || closed != 0) error = error ? error : "file_flush";
    if (!error) {
        if (!MoveFileExW(temporary.c_str(), StreamPath(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            error = "file_replace";
    }
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    }
    return error;
}
}


void mc2::platform::QuerySystemRam(std::uint64_t& used, std::uint64_t& total)
{
	used = total = 0;
	MEMORYSTATUSEX status;
	status.dwLength = sizeof( status );
	if ( GlobalMemoryStatusEx( &status ) )
	{
		total = status.ullTotalPhys;
		used = total - std::min<std::uint64_t>( total, status.ullAvailPhys );
	}
}

unsigned mc2::platform::InvokeProtected(void (*action)(void*), void* context, void** faultAddress)
{
    __try {
        action(context);
        return 0;
    } __except ((faultAddress ? (*faultAddress = GetExceptionInformation()->ExceptionRecord->ExceptionAddress) : nullptr),
                EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
}


namespace mc2::platform {
std::vector<std::string> PythonCommand() { return {"py", "-3"}; }

void SetProcessEnvironment(const char* key, const char* value)
{
    _putenv_s(key, value);
}

std::string ReadReplaceableFile(const std::filesystem::path& path)
{
    // Read once and close, sharing delete/write: the campaign importer replaces mods/.campaign-auto.json while we poll it,
    // and an ifstream held open without FILE_SHARE_DELETE makes that replace fail with Access denied.
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::string bytes;
    char chunk[4096];
    DWORD got = 0;
    while (ReadFile(file, chunk, sizeof(chunk), &got, nullptr) && got) bytes.append(chunk, got);
    CloseHandle(file);
    return bytes;
}

bool ReplaceConfigFile(const std::string& temporary, const std::string& path)
{
    return MoveFileExA(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
}

#include "../ContractProcess.hpp"
#include <chrono>

namespace mc2::platform {
std::filesystem::path CurrentExecutable()
{
    wchar_t module[32768];
    if (!GetModuleFileNameW(nullptr, module, 32768)) return {};
    return std::filesystem::path(module);
}

std::filesystem::path contractExecutable(const char* name)
{
    const auto executable = CurrentExecutable();
    if (executable.empty()) return {};
    return executable.parent_path() / (std::string(name) + ".exe");
}

// Every probe owns its child and waits for it, including the timeout path.
int runContractChild(const std::filesystem::path& executable,
                            std::initializer_list<const char*> args, unsigned timeoutMs)
{
    std::wstring command = L"\"" + executable.wstring() + L"\"";
    for (const char* arg : args) {
        const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, arg, -1, nullptr, 0);
        if (!size) return -1;
        std::wstring wide(size, L'\0');
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, arg, -1, wide.data(), size)) return -1;
        wide.pop_back();
        command += L" \"";
        size_t slashes = 0;
        for (wchar_t ch : wide) {
            if (ch == L'\\') { ++slashes; continue; }
            command.append(slashes * (ch == L'"' ? 2 : 1), L'\\');
            if (ch == L'"') command += L'\\';
            command += ch;
            slashes = 0;
        }
        command.append(slashes * 2, L'\\');
        command += L'"';
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) return -1;
    const auto wait = WaitForSingleObject(process.hProcess, timeoutMs);
    DWORD result = 1;
    const bool exited = wait == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &result);
    if (wait != WAIT_OBJECT_0) { TerminateProcess(process.hProcess, 1); WaitForSingleObject(process.hProcess, INFINITE); }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return exited ? int(result) : -1;
}
}


namespace mc2::platform {
ReadOnlyMapping::ReadOnlyMapping(std::string_view path) {
    const std::string owned(path);
    const auto file = CreateFileA(owned.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, // path-audit: loose-only (pak container itself, not a VFS key)
                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    file_ = file;
    LARGE_INTEGER length{};
    if (file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &length) && length.QuadPart > 0) {
        size = static_cast<uint64_t>(length.QuadPart);
        map_ = CreateFileMappingA(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (map_) data = static_cast<const uint8_t*>(MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0));
    }
}
ReadOnlyMapping::~ReadOnlyMapping() {
    if (data) UnmapViewOfFile(data);
    if (map_) CloseHandle(map_);
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
}
}

int mc2::platform::ProcessId() { return _getpid(); }

bool mc2::platform::ProcessAlive(int pid)
{
    if (pid <= 0) return false;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process) return GetLastError() != ERROR_INVALID_PARAMETER; // access denied: it exists
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
    CloseHandle(process);
    return alive;
}

bool mc2::platform::ReplaceNativeFile(const std::filesystem::path& source, const std::filesystem::path& destination, bool overwrite)
{
    // Flush the finished scratch to disk, then move it over the old file (retrying transient sharing errors).
    const bool replaced = mc2::durableReplace({}, {},
        [&](std::string_view) {
            const HANDLE file = CreateFileW(source.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            const bool flushed = FlushFileBuffers(file) != 0;
            CloseHandle(file);
            return flushed;
        },
        [&](std::string_view, std::string_view, unsigned& error) {
            if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH | (overwrite ? MOVEFILE_REPLACE_EXISTING : 0))) return true;
            error = GetLastError();
            return false;
        },
        [] { Sleep(mc2::kReplaceRetryMs); });
    if (!replaced)
        std::fprintf(stderr, "save: durable replace of %ls failed (win32 error %lu)\n", destination.c_str(), GetLastError());
    return replaced;
}

std::FILE* mc2::platform::OpenTraceFile(const std::filesystem::path& path) { return _wfopen(path.c_str(), L"ab"); }

char* const* mc2::platform::ProcessEnvironment() { return _environ; }

namespace mc2::platform {
namespace {
void (*invalidParameterLog)() = nullptr;

void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t)
{
    invalidParameterLog();
    __fastfail(FAST_FAIL_INVALID_ARG);
}
}

void InstallInvalidParameterHandler(void (*log)())
{
    invalidParameterLog = log;
    _set_invalid_parameter_handler(onInvalidParameter);
}

void InjectInvalidParameterFault()
{
    wchar_t* invalid = nullptr;
    wcscpy_s(invalid, 4, L"x");
}
}

mc2::platform::RenderDocModule mc2::platform::FindRenderDoc()
{
    auto module = GetModuleHandleA("renderdoc.dll");
    if (!module) module = LoadLibraryA("renderdoc.dll");
    return {module, module ? reinterpret_cast<void*>(GetProcAddress(module, "RENDERDOC_GetAPI")) : nullptr,
            "reason=renderdoc_dll_not_found hint=launch_under_renderdoccmd_capture"};
}

bool mc2::platform::ReadMappedFile(bool (*read)(void*), void* context)
{
    __try {
        return read(context);
    } __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ?
                EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

bool mc2::platform::SupportsStartupCacheWarm() { return true; }

mc2::platform::CacheWarmFile::CacheWarmFile(const char* path)
{
    // Cache warming shares loose files with readers, writers, and atomic replacement.
    const auto handle = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, // path-audit: loose-only (OS cache warm only)
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle != INVALID_HANDLE_VALUE)
        handle_ = handle;
}

mc2::platform::CacheWarmFile::~CacheWarmFile()
{
    if (handle_) CloseHandle(handle_);
}

std::uint64_t mc2::platform::CacheWarmFile::size() const
{
    LARGE_INTEGER bytes{};
    GetFileSizeEx(handle_, &bytes);
    return static_cast<std::uint64_t>(bytes.QuadPart);
}

std::size_t mc2::platform::CacheWarmFile::read(std::span<char> buffer)
{
    DWORD bytes = 0;
    return ReadFile(handle_, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes, nullptr) ? bytes : 0;
}

namespace {
std::wstring FinalPath(HANDLE handle)
{
    std::wstring path(512, L'\0');
    DWORD size = GetFinalPathNameByHandleW(handle, path.data(), static_cast<DWORD>(path.size()), FILE_NAME_NORMALIZED);
    if (size >= path.size()) {
        path.resize(size);
        size = GetFinalPathNameByHandleW(handle, path.data(), static_cast<DWORD>(path.size()), FILE_NAME_NORMALIZED);
    }
    path.resize(size < path.size() ? size : 0);
    return path;
}
}

bool mc2::platform::ContainedLogFile::open(const std::filesystem::path& directory, std::string_view name, void (*betweenOpens)(),
    void (*afterFileOpen)())
{
    close();
    // No FILE_SHARE_DELETE, and a data access so the share mode counts: while this handle is open nobody can rename or remove
    // the folder (or a folder above it).
    const HANDLE folder = CreateFileW(directory.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (folder == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(folder, &info) && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        const std::wstring folderPath = FinalPath(folder);
        const std::wstring leaf = std::filesystem::path(name).wstring();
        if (betweenOpens) betweenOpens();
        const HANDLE file = CreateFileW((directory / leaf).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            // Shared for reading only: no link of the file can be removed or renamed until the handle is closed.
            if (afterFileOpen) afterFileOpen();
            const std::wstring filePath = FinalPath(file);
            const bool plain = GetFileInformationByHandle(file, &info) &&
                !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && info.nNumberOfLinks == 1;
            const bool inside = !folderPath.empty() && filePath.size() == folderPath.size() + 1 + leaf.size() &&
                filePath.compare(0, folderPath.size(), folderPath) == 0 && filePath[folderPath.size()] == L'\\' &&
                _wcsicmp(filePath.c_str() + folderPath.size() + 1, leaf.c_str()) == 0;
            FILE_END_OF_FILE_INFO empty{};
            if (plain && inside && SetFileInformationByHandle(file, FileEndOfFileInfo, &empty, sizeof(empty)))
                handle_ = file;
            else
                CloseHandle(file);
        }
    }
    CloseHandle(folder);
    return isOpen();
}

void mc2::platform::ContainedLogFile::write(std::string_view text)
{
    DWORD written = 0;
    if (handle_ && !WriteFile(handle_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr))
        close();
}

void mc2::platform::ContainedLogFile::close()
{
    if (handle_) CloseHandle(handle_);
    handle_ = nullptr;
}
