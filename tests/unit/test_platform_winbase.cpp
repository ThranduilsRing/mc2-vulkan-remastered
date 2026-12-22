// Black-box pins for the Win32 base-API surface (GameOS/src/platform_winbase.*) and the legacy io names
// (Platform/LegacyIo.hpp). The same cases run on Windows against the real API and on POSIX against the shim,
// so each check states what both must do. INFRA-06.2 S25.
#include "doctest.h"
#include "platform_windows.h"
#include "platform_str.h"
#include "../../Platform/LegacyIo.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct ScratchDir {
    fs::path path;
    explicit ScratchDir(const char* tag)
        : path(fs::temp_directory_path() / (std::string("mc2-wb-") + tag + "-" + std::to_string(GetCurrentProcessId())))
    {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~ScratchDir() { std::error_code ec; fs::remove_all(path, ec); }
    std::string str(const char* leaf) const { return (path / leaf).string(); }
};

void put(const fs::path& where, const std::string& text)
{
    std::ofstream out(where, std::ios::binary);
    out << text;
}

std::string get(const fs::path& where)
{
    std::ifstream in(where, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

} // namespace

// Binary layout and constant values every Win32 caller relies on.
static_assert(sizeof(LARGE_INTEGER) == 8 && sizeof(ULARGE_INTEGER) == 8);
static_assert(sizeof(FILETIME) == 8 && sizeof(SYSTEMTIME) == 16);
static_assert(sizeof(WIN32_FILE_ATTRIBUTE_DATA) == 36);
static_assert(sizeof(WIN32_FIND_DATAA) == 320);
static_assert(offsetof(WIN32_FIND_DATAA, cFileName) == 44 && offsetof(WIN32_FIND_DATAA, cAlternateFileName) == 304);
static_assert(GENERIC_READ == 0x80000000u && GENERIC_WRITE == 0x40000000u);
static_assert(CREATE_NEW == 1 && CREATE_ALWAYS == 2 && OPEN_EXISTING == 3 && OPEN_ALWAYS == 4 && TRUNCATE_EXISTING == 5);
static_assert(MOVEFILE_REPLACE_EXISTING == 1 && MOVEFILE_WRITE_THROUGH == 8);
static_assert(INVALID_FILE_ATTRIBUTES == 0xffffffffu);

TEST_CASE("winbase/interlocked calls return the documented value")
{
    volatile LONG cell = 5;
    CHECK(InterlockedIncrement(&cell) == 6);
    CHECK(cell == 6);
    CHECK(InterlockedExchange(&cell, 40) == 6);
    CHECK(cell == 40);
    CHECK(InterlockedCompareExchange(&cell, 99, 41) == 40);   // mismatch: unchanged, old value returned
    CHECK(cell == 40);
    CHECK(InterlockedCompareExchange(&cell, 99, 40) == 40);   // match: swapped, old value returned
    CHECK(cell == 99);
}

TEST_CASE("winbase/ids, counter units and sleep")
{
    CHECK(reinterpret_cast<intptr_t>(INVALID_HANDLE_VALUE) == -1);
    CHECK(GetCurrentProcessId() != 0);
    CHECK(GetCurrentThreadId() != 0);
    DWORD other = 0;
    std::thread([&] { other = GetCurrentThreadId(); }).join();
    CHECK(other != 0);
    CHECK(other != GetCurrentThreadId());

    // Sleep(30) may end after one clock tick (15.6 ms by default) and a busy PC may stretch it without
    // limit, so the counter is checked against steady_clock read around it, not against fixed bounds.
    LARGE_INTEGER frequency{}, begin{}, end{};
    REQUIRE(QueryPerformanceFrequency(&frequency));
    const auto steadyBegin = std::chrono::steady_clock::now();
    REQUIRE(QueryPerformanceCounter(&begin));
    Sleep(30);
    REQUIRE(QueryPerformanceCounter(&end));
    const std::chrono::duration<double> steady = std::chrono::steady_clock::now() - steadyBegin;
    const double seconds = double(end.QuadPart - begin.QuadPart) / double(frequency.QuadPart);
    CHECK(seconds >= 0.010);
    CHECK(seconds <= steady.count() + 0.001);
}

TEST_CASE("winbase/system time and time zone are plausible")
{
    SYSTEMTIME now{};
    GetSystemTime(&now);
    CHECK(now.wYear >= 2024);
    CHECK((now.wMonth >= 1 && now.wMonth <= 12));
    CHECK((now.wDay >= 1 && now.wDay <= 31));
    CHECK(now.wDayOfWeek <= 6);
    CHECK(now.wHour <= 23);
    CHECK(now.wMinute <= 59);
    CHECK(now.wSecond <= 60);

    TIME_ZONE_INFORMATION zone{};
    const DWORD id = GetTimeZoneInformation(&zone);
    CHECK(id != 0xFFFFFFFFu);
    CHECK(std::abs(static_cast<int>(zone.Bias)) <= 24 * 60);
}

TEST_CASE("winbase/directories, deletion and attributes")
{
    ScratchDir dir("dirs");
    const std::string made = dir.str("made");
    CHECK(CreateDirectory(made.c_str(), nullptr));
    CHECK(fs::is_directory(made));
    CHECK_FALSE(CreateDirectory(made.c_str(), nullptr));
    CHECK(GetLastError() == ERROR_ALREADY_EXISTS);
    const std::string orphan = (dir.path / "no" / "parent").string();
    CHECK_FALSE(CreateDirectory(orphan.c_str(), nullptr));
    CHECK(GetLastError() == ERROR_PATH_NOT_FOUND);

    CHECK((GetFileAttributesA(made.c_str()) & FILE_ATTRIBUTE_DIRECTORY) != 0);
    CHECK(GetFileAttributesA(dir.str("absent").c_str()) == INVALID_FILE_ATTRIBUTES);
    put(dir.path / "f.txt", "x");
    const DWORD fileAttributes = GetFileAttributesA(dir.str("f.txt").c_str());
    CHECK(fileAttributes != INVALID_FILE_ATTRIBUTES);
    CHECK((fileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0);

    CHECK(SetFileAttributes(dir.str("f.txt").c_str(), FILE_ATTRIBUTE_NORMAL));
    CHECK(DeleteFile(dir.str("f.txt").c_str()));
    CHECK_FALSE(fs::exists(dir.path / "f.txt"));
    CHECK_FALSE(DeleteFile(dir.str("f.txt").c_str()));

    WIN32_FILE_ATTRIBUTE_DATA info{};
    CHECK_FALSE(GetFileAttributesExA(dir.str("f.txt").c_str(), GetFileExInfoStandard, &info));
    put(dir.path / "g.bin", std::string(1234, 'g'));
    REQUIRE(GetFileAttributesExA(dir.str("g.bin").c_str(), GetFileExInfoStandard, &info));
    CHECK(info.nFileSizeLow == 1234);
    CHECK(info.nFileSizeHigh == 0);
    CHECK((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0);
    CHECK((info.ftLastWriteTime.dwHighDateTime | info.ftLastWriteTime.dwLowDateTime) != 0);
}

TEST_CASE("winbase/directory search walks every match and then reports the end")
{
    ScratchDir dir("find");
    put(dir.path / "b.bin", "bb");
    put(dir.path / "A.BIN", "aaa");
    put(dir.path / "c.txt", "c");

    WIN32_FIND_DATAA found{};
    HANDLE search = FindFirstFileA(dir.str("*.bin").c_str(), &found);
    REQUIRE(search != INVALID_HANDLE_VALUE);
    std::set<std::string> names;
    std::vector<DWORD> sizes;
    do {
        names.insert(found.cFileName);
        sizes.push_back(found.nFileSizeLow);
    } while (FindNextFileA(search, &found));
    CHECK(GetLastError() == ERROR_NO_MORE_FILES);
    CHECK(FindClose(search));
    CHECK(names == std::set<std::string>{"A.BIN", "b.bin"});
    std::sort(sizes.begin(), sizes.end());
    CHECK(sizes == std::vector<DWORD>{2, 3});

    CHECK(FindFirstFileA(dir.str("*.none").c_str(), &found) == INVALID_HANDLE_VALUE);
    CHECK(FindFirstFileA(dir.str("c.txt").c_str(), &found) != INVALID_HANDLE_VALUE);
}

TEST_CASE("winbase/CopyFile honours the overwrite flag and keeps the bytes")
{
    ScratchDir dir("copy");
    put(dir.path / "from.dat", "payload");
    put(dir.path / "to.dat", "old");
    CHECK_FALSE(CopyFile(dir.str("from.dat").c_str(), dir.str("to.dat").c_str(), TRUE));
    CHECK(get(dir.path / "to.dat") == "old");
    CHECK(CopyFile(dir.str("from.dat").c_str(), dir.str("to.dat").c_str(), FALSE));
    CHECK(get(dir.path / "to.dat") == "payload");
    CHECK(CopyFile(dir.str("from.dat").c_str(), dir.str("new.dat").c_str(), TRUE));
    CHECK(get(dir.path / "new.dat") == "payload");
    CHECK_FALSE(CopyFile(dir.str("none.dat").c_str(), dir.str("x.dat").c_str(), FALSE));
    CHECK_FALSE(fs::exists(dir.path / "x.dat"));
}

TEST_CASE("winbase/write handles move bytes and report short reads")
{
    ScratchDir dir("rw");
    const std::string name = dir.str("rw.bin");
    HANDLE file = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    DWORD count = 99;
    CHECK(WriteFile(file, "abcdef", 6, &count, nullptr));
    CHECK(count == 6);
    CHECK(WriteFile(file, "", 0, &count, nullptr));
    CHECK(count == 0);
    CHECK(CloseHandle(file));
    CHECK(get(name) == "abcdef");

    CHECK(CreateFileA(name.c_str(), GENERIC_READ, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr) == INVALID_HANDLE_VALUE);
    CHECK(CreateFileA(dir.str("none").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) == INVALID_HANDLE_VALUE);

    file = CreateFileA(name.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    char bytes[4]{};
    CHECK(ReadFile(file, bytes, 4, &count, nullptr));
    CHECK(count == 4);
    CHECK(std::string(bytes, 4) == "abcd");
    CHECK(ReadFile(file, bytes, 4, &count, nullptr));
    CHECK(count == 2);
    CHECK(ReadFile(file, bytes, 4, &count, nullptr));
    CHECK(count == 0);
    CHECK(CloseHandle(file));
}

TEST_CASE("winbase/path and module queries")
{
    ScratchDir dir("paths");
    char full[1024]{};
    char* part = nullptr;
    const std::string relative = (fs::path(".") / "leaf.txt").string();
    const DWORD length = GetFullPathNameA(relative.c_str(), sizeof(full), full, &part);
    REQUIRE(length > 0);
    CHECK(length == std::strlen(full));
    CHECK(fs::path(full).is_absolute());
    REQUIRE(part != nullptr);
    CHECK(std::string(part) == "leaf.txt");
    char tiny[2]{};
    CHECK(GetFullPathNameA(relative.c_str(), sizeof(tiny), tiny, nullptr) > sizeof(tiny));   // too small: needed size

    char exe[1024]{};
    const DWORD exeLength = GetModuleFileNameA(nullptr, exe, sizeof(exe));
    REQUIRE(exeLength > 0);
    CHECK(exeLength == std::strlen(exe));
    CHECK(fs::is_regular_file(exe));
    wchar_t wide[1024]{};
    const DWORD wideLength = GetModuleFileNameW(nullptr, wide, 1024);
    CHECK(wideLength == exeLength);
    CHECK(fs::path(wide) == fs::path(exe));
}

TEST_CASE("winbase/replacing rename needs its flag when the target exists")
{
    ScratchDir dir("move");
    put(dir.path / "a.dat", "a");
    put(dir.path / "b.dat", "b");
    const auto a = dir.path / "a.dat", b = dir.path / "b.dat";
    CHECK_FALSE(MoveFileExW(a.wstring().c_str(), b.wstring().c_str(), 0));
    CHECK(get(b) == "b");
    CHECK(MoveFileExW(a.wstring().c_str(), b.wstring().c_str(), MOVEFILE_REPLACE_EXISTING));
    CHECK(get(b) == "a");
    CHECK_FALSE(fs::exists(a));
}

TEST_CASE("legacy io/descriptor names open, move and measure a file")
{
    ScratchDir dir("lio");
    const std::string name = dir.str("lio.bin");
    const int fd = _open(name.c_str(), _O_RDWR | _O_CREAT | _O_TRUNC | _O_BINARY, _S_IWRITE);
    REQUIRE(fd >= 0);
    CHECK(_write(fd, "0123456789", 10) == 10);
    CHECK(_lseek(fd, 4, SEEK_SET) == 4);
    char two[2]{};
    CHECK(_read(fd, two, 2) == 2);
    CHECK(std::string(two, 2) == "45");
    CHECK(_filelength(fd) == 10);
    CHECK(_close(fd) == 0);
    CHECK(_access(name.c_str(), F_OK) == 0);
    CHECK(_access(name.c_str(), R_OK | W_OK) == 0);
    CHECK(_access(dir.str("none").c_str(), F_OK) != 0);
    CHECK(_open(dir.str("none").c_str(), _O_RDONLY) < 0);

    const std::string sub = dir.str("sub");
    CHECK(_mkdir(sub.c_str()) == 0);
    CHECK(fs::is_directory(sub));
    CHECK(_rmdir(sub.c_str()) == 0);
    CHECK_FALSE(fs::exists(sub));

    static_assert(STDIN_FILENO == 0 && STDOUT_FILENO == 1 && STDERR_FILENO == 2);
    CHECK(R_OK == 4);
    CHECK(W_OK == 2);
    CHECK(F_OK == 0);
}

#ifdef PLATFORM_WINDOWS
// The Windows runtime also has most POSIX names, so calling them proves nothing: pin what each name expands to.
#define MC2_EXPANDED_TEXT(name) MC2_QUOTED(name)
#define MC2_QUOTED(text) #text
TEST_CASE("legacy io/POSIX names expand to the runtime's underscore names")
{
    CHECK(std::string(MC2_EXPANDED_TEXT(access)) == "_access");
    CHECK(std::string(MC2_EXPANDED_TEXT(chdir)) == "_chdir");
    CHECK(std::string(MC2_EXPANDED_TEXT(dup2)) == "_dup2");
    CHECK(std::string(MC2_EXPANDED_TEXT(execve)) == "_execve");
    CHECK(std::string(MC2_EXPANDED_TEXT(fileno)) == "_fileno");
    CHECK(std::string(MC2_EXPANDED_TEXT(ftruncate)) == "_chsize");
    CHECK(std::string(MC2_EXPANDED_TEXT(getcwd)) == "_getcwd");
    CHECK(std::string(MC2_EXPANDED_TEXT(isatty)) == "_isatty");
    CHECK(std::string(MC2_EXPANDED_TEXT(lseek)) == "_lseek");
    CHECK(std::string(MC2_EXPANDED_TEXT(unlink)) == "_unlink");
    CHECK(std::string(MC2_EXPANDED_TEXT(random)) == "rand");
    CHECK(std::string(MC2_EXPANDED_TEXT(srandom)) == "srand");
    CHECK(std::string(MC2_EXPANDED_TEXT(mc2_stat)) == MC2_EXPANDED_TEXT(_stat));   // the runtime maps _stat on
    CHECK(std::string(MC2_EXPANDED_TEXT(ssize_t)) == "intptr_t");
    // read/write/close stay unmapped (see LegacyIo.hpp)
    CHECK(std::string(MC2_EXPANDED_TEXT(read)) == "read");
    CHECK(std::string(MC2_EXPANDED_TEXT(write)) == "write");
    CHECK(std::string(MC2_EXPANDED_TEXT(close)) == "close");
}
#undef MC2_QUOTED
#undef MC2_EXPANDED_TEXT
#endif
