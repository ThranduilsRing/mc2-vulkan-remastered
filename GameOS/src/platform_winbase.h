// Win32 base-API subset the engine uses (files, directory search, time, atomics), implemented for POSIX hosts in
// platform_winbase.cpp. Types such as DWORD, HANDLE and LPCSTR come from platform_windef.h.
#ifndef _WINBASE_H
#define _WINBASE_H

#ifdef __cplusplus
extern "C" {
#endif

#define WINBASEAPI

// ---- 64-bit integer views -------------------------------------------------------------------------------------
union LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; };
    int64_t QuadPart;
};
union ULARGE_INTEGER {
    struct { DWORD LowPart; DWORD HighPart; };
    uint64_t QuadPart;
};

// ---- file access constants ------------------------------------------------------------------------------------
inline constexpr DWORD GENERIC_WRITE = 0x40000000u;
inline constexpr DWORD GENERIC_READ = 0x80000000u;

inline constexpr DWORD FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2, FILE_SHARE_DELETE = 4;

// creation dispositions
inline constexpr DWORD CREATE_NEW = 1, CREATE_ALWAYS = 2, OPEN_EXISTING = 3, OPEN_ALWAYS = 4, TRUNCATE_EXISTING = 5;

inline constexpr DWORD MOVEFILE_REPLACE_EXISTING = 0x1;
inline constexpr DWORD MOVEFILE_WRITE_THROUGH = 0x8;

inline constexpr DWORD INVALID_FILE_ATTRIBUTES = 0xffffffffu;
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

constexpr auto TIME_ZONE_ID_STANDARD = 1;
constexpr auto TIME_ZONE_ID_DAYLIGHT = 2;

// ---- time, thread and process ---------------------------------------------------------------------------------
BOOL QueryPerformanceCounter(LARGE_INTEGER* ticks);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* perSecond);
DWORD GetCurrentThreadId();
DWORD GetCurrentProcessId();
void Sleep(DWORD milliseconds);

// Each returns what the Win32 call does: the new value for Increment, the previous one for the other two.
inline LONG InterlockedIncrement(volatile LONG* target)
{
    return __atomic_add_fetch(target, 1, __ATOMIC_SEQ_CST);
}
inline LONG InterlockedExchange(volatile LONG* target, LONG replacement)
{
    return __atomic_exchange_n(target, replacement, __ATOMIC_SEQ_CST);
}
inline LONG InterlockedCompareExchange(volatile LONG* target, LONG replacement, LONG comparand)
{
    __atomic_compare_exchange_n(target, &comparand, replacement, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return comparand;
}

// ---- file handles ---------------------------------------------------------------------------------------------
HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD disposition,
                   DWORD flags, HANDLE templateFile);
BOOL ReadFile(HANDLE file, LPVOID buffer, DWORD size, DWORD* done, LPVOID overlapped);
BOOL WriteFile(HANDLE file, LPCVOID buffer, DWORD size, DWORD* done, LPVOID overlapped);
BOOL CloseHandle(HANDLE handle);
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags);

// ---- paths and attributes -------------------------------------------------------------------------------------
DWORD GetFileAttributesA(LPCSTR path);
DWORD GetFullPathNameA(LPCSTR path, DWORD capacity, LPSTR buffer, LPSTR* filePart);
DWORD GetModuleFileNameA(HANDLE module, LPSTR buffer, DWORD capacity);
DWORD GetModuleFileNameW(HANDLE module, LPWSTR buffer, DWORD capacity);

BOOL CreateDirectory(LPCSTR path, LPSECURITY_ATTRIBUTES security);
BOOL SetFileAttributes(LPCSTR path, DWORD attributes);
BOOL DeleteFile(LPCSTR path);
BOOL CopyFile(LPCTSTR from, LPCTSTR to, BOOL failIfExists);

// ---- time structures ------------------------------------------------------------------------------------------
struct _SYSTEMTIME {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
};
using SYSTEMTIME = _SYSTEMTIME;
using LPSYSTEMTIME = _SYSTEMTIME*;

struct _TIME_ZONE_INFORMATION {
    LONG Bias;
    WCHAR StandardName[32];
    SYSTEMTIME StandardDate;
    LONG StandardBias;
    WCHAR DaylightName[32];
    SYSTEMTIME DaylightDate;
    LONG DaylightBias;
};
using TIME_ZONE_INFORMATION = _TIME_ZONE_INFORMATION;
using LPTIME_ZONE_INFORMATION = _TIME_ZONE_INFORMATION*;

struct _FILETIME {
    DWORD dwLowDateTime, dwHighDateTime;
};
using FILETIME = _FILETIME;
using PFILETIME = _FILETIME*;
using LPFILETIME = _FILETIME*;

DWORD GetTimeZoneInformation(LPTIME_ZONE_INFORMATION zone);
VOID WINAPI GetSystemTime(LPSYSTEMTIME now);

// ---- attribute queries and directory search -------------------------------------------------------------------
struct WIN32_FILE_ATTRIBUTE_DATA {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
};
enum class GET_FILEEX_INFO_LEVELS { GetFileExInfoStandard };
using enum GET_FILEEX_INFO_LEVELS;
BOOL GetFileAttributesExA(LPCSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID data);

struct _WIN32_FIND_DATAA {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
    DWORD dwReserved0, dwReserved1;
    CHAR cFileName[MAX_PATH];
    CHAR cAlternateFileName[14];
};
using WIN32_FIND_DATAA = _WIN32_FIND_DATAA;
using PWIN32_FIND_DATAA = _WIN32_FIND_DATAA*;
using LPWIN32_FIND_DATAA = _WIN32_FIND_DATAA*;
using WIN32_FIND_DATA = WIN32_FIND_DATAA;

WINBASEAPI HANDLE WINAPI FindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA result);
WINBASEAPI BOOL WINAPI FindNextFileA(HANDLE search, LPWIN32_FIND_DATAA result);
BOOL WINAPI FindClose(HANDLE search);
WINBASEAPI DWORD WINAPI GetLastError();

// Names without the A ending, as callers written for Windows use them. Macros: no definitions, so no ODR trouble.
#define FindFirstFile FindFirstFileA
#define FindNextFile FindNextFileA

// ---- memory helpers -------------------------------------------------------------------------------------------
#define RtlMoveMemory memmove
#define RtlCopyMemory memcpy
#define RtlFillMemory(dest, count, value) memset((dest), (value), (count))
#define RtlZeroMemory(dest, count) RtlFillMemory((dest), (count), 0)
#define MoveMemory RtlMoveMemory
#define CopyMemory RtlCopyMemory
#define FillMemory RtlFillMemory
#define ZeroMemory RtlZeroMemory

#ifdef __cplusplus
}
#endif

#endif /* _WINBASE_H */
