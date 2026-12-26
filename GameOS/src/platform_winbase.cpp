#ifndef PLATFORM_WINDOWS

#include <cstdint>
#include <filesystem>
#include <errno.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <pthread.h>
#else
#include <sys/syscall.h>
#endif

#include "platform_windows.h"

static thread_local int lastErrorValue = 0;

DWORD WINAPI GetLastError()
{
    return static_cast<DWORD>(lastErrorValue);
}

BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return FALSE;

    lpPerformanceCount->QuadPart =
        static_cast<LONGLONG>(ts.tv_sec) * 1000000000LL +
        static_cast<LONGLONG>(ts.tv_nsec);
    return TRUE;
}

BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER* lpFrequency)
{
    lpFrequency->QuadPart = 1000000000LL;
    return TRUE;
}

DWORD WINAPI GetCurrentThreadId()
{
#ifdef __APPLE__
    return static_cast<DWORD>(pthread_mach_thread_np(pthread_self()));
#else
    return static_cast<DWORD>(syscall(SYS_gettid));
#endif
}

DWORD WINAPI GetCurrentProcessId()
{
    return static_cast<DWORD>(getpid());
}

void WINAPI Sleep(DWORD milliseconds)
{
    struct timespec req;
    struct timespec rem;

    req.tv_sec = static_cast<time_t>(milliseconds / 1000u);
    req.tv_nsec = static_cast<long>(milliseconds % 1000u) * 1000000L;

    while (nanosleep(&req, &rem) != 0 && errno == EINTR)
        req = rem;
}

#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstdint>

HANDLE CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                   LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
                   DWORD dwFlagsAndAttributes, HANDLE hTemplateFile)
{
    (void)dwShareMode;
    (void)lpSecurityAttributes;
    (void)dwFlagsAndAttributes;
    (void)hTemplateFile;

    int access = O_RDONLY;
    if (dwDesiredAccess & GENERIC_WRITE)
    {
        access = (dwDesiredAccess & GENERIC_READ) ? O_RDWR : O_WRONLY;
    }

    int creation = 0;
    switch (dwCreationDisposition)
    {
    case CREATE_NEW:
        creation = O_CREAT | O_EXCL;
        break;
    case CREATE_ALWAYS:
        creation = O_CREAT | O_TRUNC;
        break;
    case OPEN_EXISTING:
        creation = 0;
        break;
    case OPEN_ALWAYS:
        creation = O_CREAT;
        break;
    case TRUNCATE_EXISTING:
        if (!(dwDesiredAccess & GENERIC_WRITE))
        {
            lastErrorValue = EACCES;
            return INVALID_HANDLE_VALUE;
        }
        creation = O_TRUNC;
        break;
    default:
        lastErrorValue = EINVAL;
        return INVALID_HANDLE_VALUE;
    }

    int fd = mc2_open(lpFileName, access | creation, 0666);
    if (fd < 0)
    {
        lastErrorValue = errno;
        return INVALID_HANDLE_VALUE;
    }

    return reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(fd + 1));
}

BOOL ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
              DWORD* lpNumberOfBytesRead, LPVOID lpOverlapped)
{
    (void)lpOverlapped;

    int fd = static_cast<int>(reinterpret_cast<std::intptr_t>(hFile)) - 1;
    ssize_t result;
    do
    {
        result = read(fd, lpBuffer, nNumberOfBytesToRead);
    } while (result < 0 && errno == EINTR);

    if (result < 0)
    {
        lastErrorValue = errno;
        if (lpNumberOfBytesRead)
        {
            *lpNumberOfBytesRead = 0;
        }
        return FALSE;
    }

    if (lpNumberOfBytesRead)
    {
        *lpNumberOfBytesRead = static_cast<DWORD>(result);
    }
    return TRUE;
}

BOOL WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
               DWORD* lpNumberOfBytesWritten, LPVOID lpOverlapped)
{
    (void)lpOverlapped;

    int fd = static_cast<int>(reinterpret_cast<std::intptr_t>(hFile)) - 1;
    const char* data = static_cast<const char*>(lpBuffer);
    DWORD total = 0;

    while (total < nNumberOfBytesToWrite)
    {
        ssize_t result;
        do
        {
            result = write(fd, data + total, nNumberOfBytesToWrite - total);
        } while (result < 0 && errno == EINTR);

        if (result < 0)
        {
            lastErrorValue = errno;
            if (lpNumberOfBytesWritten)
            {
                *lpNumberOfBytesWritten = total;
            }
            return FALSE;
        }
        if (result == 0)
        {
            errno = EIO;
            lastErrorValue = errno;
            if (lpNumberOfBytesWritten)
            {
                *lpNumberOfBytesWritten = total;
            }
            return FALSE;
        }
        total += static_cast<DWORD>(result);
    }

    if (lpNumberOfBytesWritten)
    {
        *lpNumberOfBytesWritten = total;
    }
    return TRUE;
}

BOOL CloseHandle(HANDLE hObject)
{
    int fd = static_cast<int>(reinterpret_cast<std::intptr_t>(hObject)) - 1;
    return close(fd) == 0 ? TRUE : FALSE;
}

BOOL MoveFileExW(LPCWSTR existingPath, LPCWSTR newPath, DWORD flags)
{
    std::filesystem::path source(existingPath);
    std::filesystem::path target(newPath);

    std::error_code ec;
    if (!(flags & MOVEFILE_REPLACE_EXISTING)) {
        bool targetExists = std::filesystem::exists(target, ec);
        if (ec) {
            lastErrorValue = ec.value();
            return FALSE;
        }
        if (targetExists) {
            lastErrorValue = EEXIST;
            return FALSE;
        }
    }
    std::filesystem::rename(source, target, ec);
    if (ec) {
        lastErrorValue = ec.value();
        return FALSE;
    }

    if (flags & MOVEFILE_WRITE_THROUGH) {
        int fd = open(target.c_str(), O_RDONLY);
        if (fd < 0) {
            lastErrorValue = errno;
            return FALSE;
        }
        if (fsync(fd) != 0) {
            lastErrorValue = errno;
            close(fd);
            return FALSE;
        }
        close(fd);
    }

    return TRUE;
}

#include "platform_windows.h"
#include <sys/stat.h>

namespace {

constexpr long long kUnixToWindowsEpochSeconds = 11644473600LL;
constexpr unsigned long long kFileTimeTicksPerSecond = 10000000ULL;

FILETIME FileTimeFromUnix(time_t seconds, long nanoseconds) {
    const long long shifted = static_cast<long long>(seconds) + kUnixToWindowsEpochSeconds;
    const unsigned long long ticks =
        static_cast<unsigned long long>(shifted) * kFileTimeTicksPerSecond +
        static_cast<unsigned long long>(nanoseconds) / 100ULL;
    FILETIME value{};
    value.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFULL);
    value.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
    return value;
}

struct StatTimes {
    time_t access_seconds;
    long access_nanoseconds;
    time_t write_seconds;
    long write_nanoseconds;
    time_t change_seconds;
    long change_nanoseconds;
};

StatTimes ReadStatTimes(const struct stat &info) {
#if defined(__APPLE__)
    return {
        info.st_atimespec.tv_sec, static_cast<long>(info.st_atimespec.tv_nsec),
        info.st_mtimespec.tv_sec, static_cast<long>(info.st_mtimespec.tv_nsec),
        info.st_ctimespec.tv_sec, static_cast<long>(info.st_ctimespec.tv_nsec)
    };
#elif defined(_WIN32)
    return {
        info.st_atime, 0,
        info.st_mtime, 0,
        info.st_ctime, 0
    };
#else
    return {
        info.st_atim.tv_sec, static_cast<long>(info.st_atim.tv_nsec),
        info.st_mtim.tv_sec, static_cast<long>(info.st_mtim.tv_nsec),
        info.st_ctim.tv_sec, static_cast<long>(info.st_ctim.tv_nsec)
    };
#endif
}

DWORD AttributesFromMode(mode_t mode) {
    return S_ISDIR(mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

}

DWORD GetFileAttributesA(LPCSTR lpFileName) {
    struct stat info;
    if (mc2_stat(lpFileName, &info) != 0) {
        return INVALID_FILE_ATTRIBUTES;
    }
    return AttributesFromMode(info.st_mode);
}

BOOL GetFileAttributesExA(LPCSTR lpFileName, GET_FILEEX_INFO_LEVELS fInfoLevelId, LPVOID lpFileInformation) {
    (void)fInfoLevelId;
    struct stat info;
    if (mc2_stat(lpFileName, &info) != 0) {
        return FALSE;
    }
    if (lpFileInformation == nullptr) {
        return FALSE;
    }
    WIN32_FILE_ATTRIBUTE_DATA data{};
    data.dwFileAttributes = AttributesFromMode(info.st_mode);
    const unsigned long long size = static_cast<unsigned long long>(info.st_size);
    data.nFileSizeHigh = static_cast<DWORD>(size >> 32);
    data.nFileSizeLow = static_cast<DWORD>(size & 0xFFFFFFFFULL);
    const StatTimes times = ReadStatTimes(info);
    data.ftCreationTime = FileTimeFromUnix(times.change_seconds, times.change_nanoseconds);
    data.ftLastAccessTime = FileTimeFromUnix(times.access_seconds, times.access_nanoseconds);
    data.ftLastWriteTime = FileTimeFromUnix(times.write_seconds, times.write_nanoseconds);
    *static_cast<WIN32_FILE_ATTRIBUTE_DATA *>(lpFileInformation) = data;
    return TRUE;
}

#include <cstdlib>
#include <cstring>
#include <string>
#include <system_error>
#include <unistd.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

DWORD GetFullPathNameA(LPCSTR lpFileName, DWORD nBufferLength, LPSTR lpBuffer, LPSTR* lpFilePart)
{
    if (lpFileName == nullptr)
        return 0;

    std::error_code ec;
    std::filesystem::path path = std::filesystem::absolute(std::filesystem::path(lpFileName), ec);
    if (ec)
        return 0;

    path = path.lexically_normal();
    const std::string full = path.string();
    const DWORD required = static_cast<DWORD>(full.size() + 1);

    if (nBufferLength < required)
        return required;

    if (lpBuffer == nullptr)
        return 0;

    std::memcpy(lpBuffer, full.c_str(), required);

    if (lpFilePart != nullptr)
    {
        const std::string::size_type slash = full.rfind('/');
        if (slash == std::string::npos)
            *lpFilePart = lpBuffer;
        else
            *lpFilePart = lpBuffer + slash + 1;
    }

    return static_cast<DWORD>(full.size());
}

DWORD GetModuleFileNameA(HANDLE hModule, LPSTR lpFilename, DWORD nSize)
{
    (void)hModule;

    if (lpFilename == nullptr || nSize == 0)
        return 0;

#ifdef __APPLE__
    uint32_t size = nSize;
    if (_NSGetExecutablePath(lpFilename, &size) != 0)
        return 0;
    lpFilename[nSize - 1] = '\0';
    return static_cast<DWORD>(std::strlen(lpFilename));
#else
    const ssize_t length = readlink("/proc/self/exe", lpFilename, static_cast<size_t>(nSize - 1));
    if (length < 0)
        return 0;
    lpFilename[static_cast<size_t>(length)] = '\0';
    return static_cast<DWORD>(length);
#endif
}

DWORD GetModuleFileNameW(HANDLE hModule, LPWSTR lpFilename, DWORD nSize)
{
    if (lpFilename == nullptr || nSize == 0)
        return 0;

    char temporary[4096];
    const DWORD length = GetModuleFileNameA(hModule, temporary, static_cast<DWORD>(sizeof(temporary)));
    if (length == 0)
        return 0;

    const size_t converted = std::mbstowcs(lpFilename, temporary, static_cast<size_t>(nSize - 1));
    if (converted == static_cast<size_t>(-1))
        return 0;

    lpFilename[converted] = L'\0';
    return static_cast<DWORD>(converted);
}

#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

VOID WINAPI GetSystemTime(LPSYSTEMTIME lpSystemTime)
{
    struct timeval tv;
    gettimeofday(&tv, nullptr);

    time_t seconds = tv.tv_sec;
    struct tm utc;
    gmtime_r(&seconds, &utc);

    lpSystemTime->wYear = static_cast<WORD>(utc.tm_year + 1900);
    lpSystemTime->wMonth = static_cast<WORD>(utc.tm_mon + 1);
    lpSystemTime->wDayOfWeek = static_cast<WORD>(utc.tm_wday);
    lpSystemTime->wDay = static_cast<WORD>(utc.tm_mday);
    lpSystemTime->wHour = static_cast<WORD>(utc.tm_hour);
    lpSystemTime->wMinute = static_cast<WORD>(utc.tm_min);
    lpSystemTime->wSecond = static_cast<WORD>(utc.tm_sec);
    lpSystemTime->wMilliseconds = 0;
}

DWORD WINAPI GetTimeZoneInformation(LPTIME_ZONE_INFORMATION lpTimeZoneInformation)
{
    struct timeval tv;
    struct timezone tz;
    gettimeofday(&tv, &tz);

    lpTimeZoneInformation->Bias = tz.tz_minuteswest;
    wcscpy(lpTimeZoneInformation->StandardName, L"EST");
    lpTimeZoneInformation->StandardBias = 0;
    GetSystemTime(&lpTimeZoneInformation->StandardDate);

    return TIME_ZONE_ID_STANDARD;
}

BOOL WINAPI CreateDirectory(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES)
{
    if (mkdir(lpPathName, 0700) == 0)
        return TRUE;

    int err = errno;
    if (err == EEXIST)
        lastErrorValue = ERROR_ALREADY_EXISTS;
    else if (err == ENOENT)
        lastErrorValue = ERROR_PATH_NOT_FOUND;
    else
        lastErrorValue = err;

    return FALSE;
}

BOOL WINAPI SetFileAttributes(LPCSTR, DWORD)
{
    return TRUE;
}

BOOL WINAPI DeleteFile(LPCSTR lpFileName)
{
    return unlink(lpFileName) == 0 ? TRUE : FALSE;
}

#include "platform_windows.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace {

constexpr size_t kCopyBufferSize = 64 * 1024;

void RestoreSourceTimes(LPCTSTR path, const struct stat& sourceStat)
{
    struct timeval times[2];
#if defined(__APPLE__)
    times[0].tv_sec = sourceStat.st_atimespec.tv_sec;
    times[0].tv_usec = static_cast<suseconds_t>(sourceStat.st_atimespec.tv_nsec / 1000);
    times[1].tv_sec = sourceStat.st_mtimespec.tv_sec;
    times[1].tv_usec = static_cast<suseconds_t>(sourceStat.st_mtimespec.tv_nsec / 1000);
#else
    times[0].tv_sec = sourceStat.st_atim.tv_sec;
    times[0].tv_usec = static_cast<suseconds_t>(sourceStat.st_atim.tv_nsec / 1000);
    times[1].tv_sec = sourceStat.st_mtim.tv_sec;
    times[1].tv_usec = static_cast<suseconds_t>(sourceStat.st_mtim.tv_nsec / 1000);
#endif
    utimes(path, times);
}

} // namespace

BOOL CopyFile(LPCTSTR sourcePath, LPCTSTR targetPath, BOOL failIfExists)
{
    if (sourcePath == nullptr || targetPath == nullptr)
        return FALSE;

    int sourceFd = open(sourcePath, O_RDONLY);
    if (sourceFd < 0)
        return FALSE;

    int targetFlags = O_WRONLY | O_CREAT;
    if (failIfExists)
        targetFlags |= O_EXCL;

    int targetFd = open(targetPath, targetFlags, 0666);
    if (targetFd < 0) {
        close(sourceFd);
        return FALSE;
    }

    struct stat sourceStat;
    struct stat targetStat;
    if (fstat(sourceFd, &sourceStat) != 0 || fstat(targetFd, &targetStat) != 0) {
        close(targetFd);
        close(sourceFd);
        return FALSE;
    }

    if (sourceStat.st_dev == targetStat.st_dev && sourceStat.st_ino == targetStat.st_ino) {
        close(targetFd);
        close(sourceFd);
        return FALSE;
    }

    if (ftruncate(targetFd, 0) != 0) {
        close(targetFd);
        close(sourceFd);
        return FALSE;
    }

    char buffer[kCopyBufferSize];
    bool copied = true;

    for (;;) {
        ssize_t bytesRead;
        do {
            bytesRead = read(sourceFd, buffer, sizeof(buffer));
        } while (bytesRead < 0 && errno == EINTR);

        if (bytesRead < 0) {
            copied = false;
            break;
        }
        if (bytesRead == 0)
            break;

        ssize_t bytesWritten;
        do {
            bytesWritten = write(targetFd, buffer, static_cast<size_t>(bytesRead));
        } while (bytesWritten < 0 && errno == EINTR);

        if (bytesWritten != bytesRead) {
            copied = false;
            break;
        }
    }

    close(sourceFd);
    if (close(targetFd) != 0 || !copied)
        return FALSE;

    RestoreSourceTimes(sourcePath, sourceStat);
    return TRUE;
}

#include <dirent.h>
#include <fnmatch.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include <filesystem>
#include <memory>


struct Mc2FindFileState
{
    std::vector<std::string> names;
    std::string directory;
    std::size_t index;
};

HANDLE WINAPI FindFirstFileA(LPCSTR lpFileName, LPWIN32_FIND_DATAA lpFindFileData)
{
    if (!lpFileName || !lpFindFileData)
    {
        lastErrorValue = EINVAL;
        return INVALID_HANDLE_VALUE;
    }

    std::string searchPath(lpFileName);
    std::replace(searchPath.begin(), searchPath.end(), '\\', '/');

    const std::filesystem::path parsedPath(searchPath);
    const std::string pattern = parsedPath.filename().string();
    const std::filesystem::path parentPath = parsedPath.parent_path();
    std::string directory = mc2_native_path(parentPath.empty() ? std::string(".") : parentPath.string());

    DIR* dir = opendir(directory.c_str());
    if (!dir)
    {
        lastErrorValue = errno;
        return INVALID_HANDLE_VALUE;
    }
    const std::unique_ptr<DIR, decltype(&closedir)> directoryGuard(dir, &closedir);

    std::vector<std::string> names;
    for (;;)
    {
        errno = 0;
        const dirent* entry = readdir(dir);
        if (!entry)
        {
            if (errno != 0)
            {
                lastErrorValue = errno;
                return INVALID_HANDLE_VALUE;
            }
            break;
        }

        const std::string name(entry->d_name);
        if (fnmatch(pattern.c_str(), name.c_str(), FNM_PATHNAME | FNM_CASEFOLD) == 0)
            names.push_back(name);
    }

    if (names.empty())
    {
        lastErrorValue = ENOENT;
        return INVALID_HANDLE_VALUE;
    }
    std::sort(names.begin(), names.end(), [](const std::string& left, const std::string& right) {
        return std::strcoll(left.c_str(), right.c_str()) < 0;
    });

    Mc2FindFileState* state = new (std::nothrow) Mc2FindFileState{std::move(names), directory, 0};
    if (!state)
    {
        lastErrorValue = ENOMEM;
        return INVALID_HANDLE_VALUE;
    }

    const HANDLE handle = reinterpret_cast<HANDLE>(state);
    if (!FindNextFileA(handle, lpFindFileData))
    {
        delete state;
        return INVALID_HANDLE_VALUE;
    }
    return handle;
}

BOOL WINAPI FindNextFileA(HANDLE hFindFile, LPWIN32_FIND_DATAA lpFindFileData)
{
    if (!lpFindFileData)
    {
        lastErrorValue = EINVAL;
        return FALSE;
    }

    Mc2FindFileState* state = reinterpret_cast<Mc2FindFileState*>(hFindFile);
    const bool invalidHandle = !hFindFile || hFindFile == INVALID_HANDLE_VALUE;
    if (invalidHandle || state->index >= state->names.size())
    {
        const DWORD noMoreFiles = ERROR_NO_MORE_FILES;
        lastErrorValue = noMoreFiles;
        return FALSE;
    }

    const std::string name = state->names[state->index++];
    std::string fullPath = state->directory;
    if (!fullPath.empty() && fullPath.back() != '/')
        fullPath += '/';
    fullPath += name;

    WIN32_FILE_ATTRIBUTE_DATA attributes;
    if (!GetFileAttributesExA(fullPath.c_str(), GetFileExInfoStandard, &attributes))
    {
        std::memset(lpFindFileData, 0, sizeof(*lpFindFileData));
        return TRUE;
    }

    std::memset(lpFindFileData, 0, sizeof(*lpFindFileData));
    lpFindFileData->dwFileAttributes = attributes.dwFileAttributes;
    lpFindFileData->ftCreationTime = attributes.ftCreationTime;
    lpFindFileData->ftLastAccessTime = attributes.ftLastAccessTime;
    lpFindFileData->ftLastWriteTime = attributes.ftLastWriteTime;
    lpFindFileData->nFileSizeHigh = attributes.nFileSizeHigh;
    lpFindFileData->nFileSizeLow = attributes.nFileSizeLow;

    const std::size_t capacity = sizeof(lpFindFileData->cFileName);
    std::strncpy(lpFindFileData->cFileName, name.c_str(), capacity - 1);
    lpFindFileData->cFileName[capacity - 1] = '\0';
    return TRUE;
}

BOOL WINAPI FindClose(HANDLE hFindFile)
{
    if (hFindFile && hFindFile != INVALID_HANDLE_VALUE)
        delete reinterpret_cast<Mc2FindFileState*>(hFindFile);
    return TRUE;
}

#endif
