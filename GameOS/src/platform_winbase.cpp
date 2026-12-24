#if !defined(PLATFORM_WINDOWS)

// POSIX implementations of the Win32 file, time and thread calls the engine uses.

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <libgen.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#include <utime.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <pthread.h>
#endif

#include "mc2fmt.h"
#include "platform_str.h"
#include "platform_windows.h"

static thread_local int gGetLastError = 0;

BOOL QueryPerformanceCounter(LARGE_INTEGER* value)
{
    timespec ts{};
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return FALSE;
    value->QuadPart = static_cast<int64_t>(ts.tv_sec) * 1000000000 + ts.tv_nsec;
    return TRUE;
}
BOOL QueryPerformanceFrequency(LARGE_INTEGER* value) { value->QuadPart = 1000000000; return TRUE; }
#ifdef __APPLE__
DWORD GetCurrentThreadId() { return pthread_mach_thread_np(pthread_self()); }
#else
DWORD GetCurrentThreadId() { return static_cast<DWORD>(syscall(SYS_gettid)); }
#endif
DWORD GetCurrentProcessId() { return static_cast<DWORD>(getpid()); }

void Sleep(DWORD ms) { timespec ts{ms / 1000, static_cast<long>(ms % 1000) * 1000000}; while (nanosleep(&ts, &ts) && errno == EINTR) {} }

HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD, LPSECURITY_ATTRIBUTES, DWORD disposition, DWORD, HANDLE)
{
    int flags = (access & GENERIC_WRITE) ? ((access & GENERIC_READ) ? O_RDWR : O_WRONLY) : O_RDONLY;
    switch (disposition) {
    case CREATE_NEW: flags |= O_CREAT | O_EXCL; break;
    case CREATE_ALWAYS: flags |= O_CREAT | O_TRUNC; break;
    case OPEN_EXISTING: break;
    case OPEN_ALWAYS: flags |= O_CREAT; break;
    case TRUNCATE_EXISTING:
        if (!(access & GENERIC_WRITE)) { gGetLastError = EACCES; return INVALID_HANDLE_VALUE; }
        flags |= O_TRUNC;
        break;
    default: gGetLastError = EINVAL; return INVALID_HANDLE_VALUE;
    }
    const int fd = mc2_open(path, flags, 0666);
    if (fd < 0) { gGetLastError = errno; return INVALID_HANDLE_VALUE; }
    return reinterpret_cast<HANDLE>(intptr_t(fd) + 1);
}
BOOL ReadFile(HANDLE file, LPVOID data, DWORD size, DWORD* count, LPVOID)
{
    ssize_t result;
    do { result = read(static_cast<int>(reinterpret_cast<intptr_t>(file) - 1), data, size); } while (result < 0 && errno == EINTR);
    if (count) *count = result < 0 ? 0 : static_cast<DWORD>(result);
    if (result < 0) gGetLastError = errno;
    return result >= 0;
}
BOOL WriteFile(HANDLE file, LPCVOID data, DWORD size, DWORD* count, LPVOID)
{
    const char* bytes = static_cast<const char*>(data);
    DWORD written = 0;
    while (written < size) {
        const auto n = write(static_cast<int>(reinterpret_cast<intptr_t>(file) - 1), bytes + written, size - written);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { gGetLastError = n < 0 ? errno : EIO; if (count) *count = written; return FALSE; }
        written += static_cast<DWORD>(n);
    }
    if (count) *count = written;
    return TRUE;
}
BOOL CloseHandle(HANDLE file) { return close(static_cast<int>(reinterpret_cast<intptr_t>(file) - 1)) == 0; }
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags)
{
    std::error_code error;
    const std::filesystem::path destination(to);
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && std::filesystem::exists(destination, error)) {
        gGetLastError = EEXIST; return FALSE;
    }
    if (error) { gGetLastError = error.value(); return FALSE; }
    std::filesystem::rename(std::filesystem::path(from), destination, error);
    if (error) { gGetLastError = error.value(); return FALSE; }
    if (flags & MOVEFILE_WRITE_THROUGH) {
        const int fd = open(destination.c_str(), O_RDONLY);
        if (fd < 0) { gGetLastError = errno; return FALSE; }
        const bool flushed = fsync(fd) == 0;
        if (!flushed) gGetLastError = errno;
        close(fd);
        if (!flushed) return FALSE;
    }
    return TRUE;
}
DWORD GetFileAttributesA(LPCSTR path)
{
    struct stat st{};
    if (mc2_stat(path, &st)) return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
BOOL GetFileAttributesExA(LPCSTR path, GET_FILEEX_INFO_LEVELS, LPVOID output)
{
    struct stat st{};
    if (mc2_stat(path, &st)) return FALSE;
    auto& out = *static_cast<WIN32_FILE_ATTRIBUTE_DATA*>(output);
    out = {};
    out.dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    auto time = [](timespec ts) { const uint64_t t = (static_cast<uint64_t>(ts.tv_sec) + 11644473600ull) * 10000000 + ts.tv_nsec / 100; return FILETIME{static_cast<DWORD>(t), static_cast<DWORD>(t >> 32)}; };
#if defined(__APPLE__)
    out.ftCreationTime = time(st.st_ctimespec);
    out.ftLastAccessTime = time(st.st_atimespec);
    out.ftLastWriteTime = time(st.st_mtimespec);
#else
    out.ftCreationTime = time(st.st_ctim);
    out.ftLastAccessTime = time(st.st_atim);
    out.ftLastWriteTime = time(st.st_mtim);
#endif
    out.nFileSizeLow = DWORD(st.st_size);
    out.nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_size) >> 32);
    return TRUE;
}
DWORD GetFullPathNameA(LPCSTR path, DWORD capacity, LPSTR out, LPSTR* filePart)
{
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error).lexically_normal().string();
    if (error) return 0;
    if (capacity <= absolute.size()) return DWORD(absolute.size() + 1);
    std::memcpy(out, absolute.c_str(), absolute.size() + 1);
    if (filePart) { auto* slash = std::strrchr(out, '/'); *filePart = slash ? slash + 1 : out; }
    return DWORD(absolute.size());
}
DWORD GetModuleFileNameA(HANDLE, LPSTR out, DWORD capacity)
{
    if (!capacity) return 0;
#ifdef __APPLE__
    uint32_t size = capacity;
    return _NSGetExecutablePath(out, &size) == 0 ? DWORD(std::strlen(out)) : 0;
#else
    const auto count = readlink("/proc/self/exe", out, capacity - 1);
    if (count < 0) return 0;
    out[count] = 0;
    return DWORD(count);
#endif
}
DWORD GetModuleFileNameW(HANDLE module, LPWSTR out, DWORD capacity)
{
    char path[4096];
    if (!capacity || !GetModuleFileNameA(module, path, sizeof(path))) return 0;
    const auto count = mbstowcs(out, path, capacity - 1);
    if (count == static_cast<size_t>(-1)) return 0;
    out[count] = 0;
    return DWORD(count);
}

DWORD GetTimeZoneInformation(LPTIME_ZONE_INFORMATION tzi)
{

    const wchar_t* tzn = L"EST";
    wcscpy(tzi -> StandardName, tzn);
    tzi -> StandardBias = 0;
    GetSystemTime(&tzi -> StandardDate);

    struct timeval tv;
    struct timezone tz;
    gettimeofday(&tv, &tz);
    tzi -> Bias = tz.tz_minuteswest; // sebi !NB check this

    return TIME_ZONE_ID_STANDARD;

}

VOID WINAPI GetSystemTime(LPSYSTEMTIME t)
{
    time_t tim = time(nullptr);
    struct tm* gm_time_data = gmtime(&tim);

    t -> wYear = 1900 + gm_time_data -> tm_year;
    t -> wMonth = 1 + gm_time_data -> tm_mon;
    t -> wDayOfWeek = gm_time_data -> tm_wday;
    t -> wDay = gm_time_data -> tm_mday;
    t -> wHour = gm_time_data -> tm_hour;
    t -> wMinute = gm_time_data -> tm_min;
    t -> wSecond = gm_time_data -> tm_sec;
    t -> wMilliseconds = 0;
}

BOOL CreateDirectory(LPCSTR dir, LPSECURITY_ATTRIBUTES)
{
    if (mkdir(dir, S_IRWXU) == 0)
        return TRUE;

    const int err = errno;
    gGetLastError = (err == EEXIST) ? ERROR_ALREADY_EXISTS
                  : (err == ENOENT) ? ERROR_PATH_NOT_FOUND
                  : err;
    return FALSE;
}

BOOL SetFileAttributes(LPCSTR, DWORD)
{
    return TRUE; // POSIX has no equivalent attribute bits to apply
}

BOOL DeleteFile(LPCSTR file)
{
    return unlink(file) == 0;
}

DWORD WINAPI GetLastError()
{
    return static_cast<DWORD>(gGetLastError);
}

namespace {

// Closes a descriptor when it goes out of scope, so no early return can leak one.
struct FdGuard {
    int fd = -1;
    FdGuard() = default;
    explicit FdGuard(int descriptor) : fd(descriptor) {}
    FdGuard(const FdGuard&) = delete;
    FdGuard& operator=(const FdGuard&) = delete;
    ~FdGuard() { close_now(); }
    // Returns false when close() itself reported an error (a delayed write failure shows up here).
    bool close_now() {
        if (fd < 0) return true;
        const int rc = ::close(fd);
        fd = -1;
        return rc == 0;
    }
};

} // namespace

BOOL CopyFile(LPCTSTR source, LPCTSTR target, BOOL failIfExists)
{
    if (source == nullptr || target == nullptr) return FALSE;

    // Both paths are used exactly as given: no case-insensitive lookup, no translation (a lookup could
    // make a new target overwrite an existing file whose name differs only in case).
    FdGuard in(open(source, O_RDONLY));
    if (in.fd < 0) return FALSE;

    // The decision "target already exists" is made by the open itself (O_EXCL), not by a prior check.
    // No O_TRUNC yet: if both names are one file, truncating here would destroy the source.
    int outFlags = O_WRONLY | O_CREAT;
    if (failIfExists) outFlags |= O_EXCL;
    FdGuard out(open(target, outFlags,S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH));
    if (out.fd < 0) return FALSE;

    struct stat inInfo{}, outInfo{};
    if (fstat(in.fd, &inInfo) != 0 || fstat(out.fd, &outInfo) != 0) return FALSE;
    if (inInfo.st_dev == outInfo.st_dev && inInfo.st_ino == outInfo.st_ino) return FALSE;

    // Only now is it safe to drop the old contents of an existing, longer target.
    if (ftruncate(out.fd, 0) != 0) return FALSE;

    std::vector<char> buffer(64 * 1024);
    for (;;) {
        const ssize_t got = read(in.fd, buffer.data(), buffer.size());
        if (got < 0) {
            if (errno == EINTR) continue;
            return FALSE;
        }
        if (got == 0) break;
        ssize_t put;
        do { put = write(out.fd, buffer.data(), static_cast<size_t>(got)); } while (put < 0 && errno == EINTR);
        if (put != got) return FALSE;   // error or short write
    }
    if (!out.close_now()) return FALSE;
    in.close_now();

    // Put the source's own times (as seen at open) back: reading it moved its access time.
    // Best effort; the copy already succeeded.
    timeval times[2];
#ifdef __APPLE__
    const timespec accessed = inInfo.st_atimespec, modified = inInfo.st_mtimespec;
#else
    const timespec accessed = inInfo.st_atim, modified = inInfo.st_mtim;
#endif
    times[0] = {accessed.tv_sec, static_cast<suseconds_t>(accessed.tv_nsec / 1000)};
    times[1] = {modified.tv_sec, static_cast<suseconds_t>(modified.tv_nsec / 1000)};
    utimes(source, times);
    return TRUE;
}

namespace {

// State behind a FindFirstFile handle: the matched names, sorted, and a cursor.
struct FileSearch {
    std::filesystem::path folder;
    std::vector<std::string> names;
    std::size_t next = 0;
};

} // namespace

static void FillFindData(const char* dir, const char* name, LPWIN32_FIND_DATAA out) {
    *out = {};
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    const auto path = (std::filesystem::path(dir) / name).string();
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &attributes)) return;
    out->dwFileAttributes = attributes.dwFileAttributes;
    out->ftCreationTime = attributes.ftCreationTime;
    out->ftLastAccessTime = attributes.ftLastAccessTime;
    out->ftLastWriteTime = attributes.ftLastWriteTime;
    out->nFileSizeLow = attributes.nFileSizeLow;
    out->nFileSizeHigh = attributes.nFileSizeHigh;
    mc2::fmt::to_buf(out->cFileName, "{}", mc2::fmt::safe(name));
}

HANDLE WINAPI FindFirstFileA(LPCSTR filename, LPWIN32_FIND_DATAA result)
{
    if (filename == nullptr || result == nullptr) {
        gGetLastError = EINVAL;
        return INVALID_HANDLE_VALUE;
    }

    std::string spec(filename);
    std::replace(spec.begin(), spec.end(), '\\', '/');
    const std::filesystem::path specPath(spec);
    const std::string pattern = specPath.filename().string();

    auto search = std::make_unique<FileSearch>();
    search->folder = mc2_native_path(specPath.has_parent_path() ? specPath.parent_path().string()
                                                                : std::string("."));

    DIR* raw = opendir(search->folder.c_str());
    if (raw == nullptr) {
        gGetLastError = errno;
        return INVALID_HANDLE_VALUE;
    }
    const std::unique_ptr<DIR, int (*)(DIR*)> dir(raw, closedir);

    while (true) {
        errno = 0;
        const dirent* item = readdir(dir.get());
        if (item == nullptr) {
            if (errno != 0) {
                gGetLastError = errno;
                return INVALID_HANDLE_VALUE;
            }
            break;
        }
        if (fnmatch(pattern.c_str(), item->d_name, FNM_PATHNAME | FNM_CASEFOLD) == 0)
            search->names.emplace_back(item->d_name);
    }

    if (search->names.empty()) {
        gGetLastError = ENOENT;
        return INVALID_HANDLE_VALUE;
    }
    std::sort(search->names.begin(), search->names.end(),
        [](const std::string& a, const std::string& b) { return std::strcoll(a.c_str(), b.c_str()) < 0; });

    // The first match is returned by the call itself.
    FindNextFileA(search.get(), result);
    return search.release();
}

BOOL WINAPI FindNextFileA(HANDLE handle, LPWIN32_FIND_DATAA result)
{
    if (result == nullptr) {
        gGetLastError = EINVAL;
        return FALSE;
    }
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
        gGetLastError = ERROR_NO_MORE_FILES;
        return FALSE;
    }
    auto* search = static_cast<FileSearch*>(handle);
    if (search->next >= search->names.size()) {
        gGetLastError = ERROR_NO_MORE_FILES;
        return FALSE;
    }
    FillFindData(search->folder.c_str(), search->names[search->next].c_str(), result);
    ++search->next;
    return TRUE;
}

BOOL WINAPI FindClose(HANDLE handle)
{
    if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
        delete static_cast<FileSearch*>(handle);
    return TRUE;
}

#endif
