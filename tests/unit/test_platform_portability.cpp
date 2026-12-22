#include "../../GameOS/include/steady_ticks.h"
#include "doctest.h"
#include "Gates/gate_cold.h"
#include "platform_windows.h"
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <type_traits>
#include "platform_str.h"
#include "../../Platform/FileSystem.cpp"

TEST_CASE("platform/user directory rejects an empty span") {
    CHECK_FALSE(mc2::platform::GetUserDataDirectory({}));
}

// Trigger: Platform/FileSystem.cpp GetUserDataDirectory / UserDirOverride, Gates MC2_USER_DIR.
TEST_CASE("platform/MC2_USER_DIR replaces the per-user root, or falls back to the default") {
    namespace fs = std::filesystem;
    using UserDirOverride = mc2::gate::ScopedOverride<"MC2_USER_DIR">;
    const UserDirOverride defaultDir("");
    const auto userDir = [] {
        std::array<char, 1024> buf{};
        REQUIRE(mc2::platform::GetUserDataDirectory(buf));
        return std::string(buf.data());
    };
    const std::string normal = userDir();   // unset/empty: the profile-derived folder
    const fs::path base = fs::temp_directory_path() / "mc2_user_dir_fixture";
    fs::remove_all(base);
    SUBCASE("set: that folder is used and created") {
        const std::string want = (base / "profile").string();
        const UserDirOverride overrideDir(want.c_str());
        CHECK(userDir() == want);
        CHECK(fs::is_directory(base / "profile"));
    }
    SUBCASE("relative path is ignored") {
        const UserDirOverride overrideDir("relative/dir");
        CHECK(userDir() == normal);
        CHECK_FALSE(fs::exists("relative/dir"));
    }
    SUBCASE("uncreatable (a file in the way) falls back to the default") {
        fs::create_directories(base);
        std::ofstream(base / "blocker") << "x";
        const std::string bad = (base / "blocker" / "sub").string();
        const UserDirOverride overrideDir(bad.c_str());
        CHECK(userDir() == normal);
    }
    fs::remove_all(base);
}

static_assert(std::is_same_v<PINT_PTR, INT_PTR*>);
static_assert(std::is_same_v<PUINT_PTR, UINT_PTR*>);
static_assert(std::is_same_v<PLONG_PTR, LONG_PTR*>);
static_assert(std::is_same_v<PULONG_PTR, ULONG_PTR*>);
static_assert(std::is_same_v<PULONG, ULONG*>);
static_assert(std::is_same_v<LPLONG, LONG*>);

TEST_CASE("platform/Win32 data widths and monotonic counter")
{
    CHECK(sizeof(DWORD) == 4);
    CHECK(sizeof(LONG) == 4);
    CHECK(sizeof(INT_PTR) == sizeof(void*));
    LARGE_INTEGER before{}, after{}, frequency{};
    REQUIRE(QueryPerformanceFrequency(&frequency));
    REQUIRE(QueryPerformanceCounter(&before));
    const auto milliseconds = mc2::time::ticks64();
    Sleep(1);
    REQUIRE(QueryPerformanceCounter(&after));
    CHECK(frequency.QuadPart > 0);
    CHECK(after.QuadPart > before.QuadPart);
    CHECK(mc2::time::ticks64() >= milliseconds);
}

#ifndef _WIN32
TEST_CASE("platform/native path preserves parents for new and ambiguous children")
{
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("mc2-case-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(dir / "Data/Saves");
    struct Cleanup { fs::path p; ~Cleanup() { fs::remove_all(p); } } cleanup{dir};
    std::ofstream(dir / "Data/Saves/Slot1.fit") << "upper";
    std::ofstream(dir / "Data/Saves/slot1.fit") << "lower";
    CHECK(mc2_native_path((dir / "data/saves/Slot1.fit").string()) == (dir / "Data/Saves/Slot1.fit").string());
    CHECK(mc2_native_path((dir / "data/saves/SLOT1.FIT").string()) == (dir / "Data/Saves/SLOT1.FIT").string());
    CHECK(mc2_native_path((dir / "data/saves/New.fit").string()) == (dir / "Data/Saves/New.fit").string());
    fs::create_directories(dir / "Data/Saves/Alias");
    fs::create_directories(dir / "Data/Saves/alias");
    CHECK(mc2_native_path((dir / "data/saves/ALIAS/New.fit").string()) == (dir / "Data/Saves/ALIAS/New.fit").string());
}

TEST_CASE("platform/file dispositions and failures report native errors")
{
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("mc2-disposition-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(dir);
    struct Cleanup { fs::path p; ~Cleanup() { fs::remove_all(p); } } cleanup{dir};
    const auto path = (dir / "save.fit").string();
    auto open = [&](DWORD disposition) {
        return CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
    };
    auto file = open(OPEN_ALWAYS);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    DWORD count = 0;
    REQUIRE(WriteFile(file, "hello", 5, &count, nullptr));
    REQUIRE(CloseHandle(file));
    CHECK(open(CREATE_NEW) == INVALID_HANDLE_VALUE);
    CHECK(GetLastError() == EEXIST);
    file = open(OPEN_ALWAYS);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    CHECK(fs::file_size(path) == 5);
    REQUIRE(CloseHandle(file));
    file = open(TRUNCATE_EXISTING);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    CHECK(fs::file_size(path) == 0);
    REQUIRE(CloseHandle(file));
    fs::remove(path);
    CHECK(open(TRUNCATE_EXISTING) == INVALID_HANDLE_VALUE);
    CHECK(GetLastError() == ENOENT);
    file = open(CREATE_NEW);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    REQUIRE(CloseHandle(file));
    char byte{};
    CHECK_FALSE(ReadFile(INVALID_HANDLE_VALUE, &byte, 1, &count, nullptr));
    CHECK(count == 0);
    CHECK(GetLastError() == EBADF);
    CHECK_FALSE(WriteFile(INVALID_HANDLE_VALUE, "x", 1, &count, nullptr));
    CHECK(count == 0);
    CHECK(GetLastError() == EBADF);
    CHECK_FALSE(MoveFileExW((dir / "missing").wstring().c_str(), (dir / "renamed").wstring().c_str(), 0));
    CHECK(GetLastError() == ENOENT);
    CHECK_FALSE(MoveFileExW((dir / "missing").wstring().c_str(), fs::path(path).wstring().c_str(), 0));
    CHECK(GetLastError() == EEXIST);
}
#endif

TEST_CASE("platform/file handles and atomic replacement preserve bytes")
{
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("mc2-platform-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(dir);
    struct Cleanup { fs::path dir; ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); } } cleanup{dir};
    const auto source = dir / "source.bin", destination = dir / "Destination.bin";
    const auto sourceText = source.string();
    struct File {
        HANDLE value;
        ~File() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    };
    {
        File file{CreateFileA(sourceText.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
        REQUIRE(file.value != INVALID_HANDLE_VALUE);
        DWORD count = 0;
        REQUIRE(WriteFile(file.value, "hello", 5, &count, nullptr));
        CHECK(count == 5);
    }
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    REQUIRE(GetFileAttributesExA(sourceText.c_str(), GetFileExInfoStandard, &attributes));
    CHECK(attributes.nFileSizeLow == 5);
    CHECK(attributes.nFileSizeHigh == 0);
    { std::ofstream out(destination); out << "old"; }
    REQUIRE(MoveFileExW(source.wstring().c_str(), destination.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
    CHECK_FALSE(fs::exists(source));
    WIN32_FIND_DATAA found{};
    const auto search = FindFirstFileA((dir / "*.bin").string().c_str(), &found);
    REQUIRE(search != INVALID_HANDLE_VALUE);
    CHECK(found.nFileSizeLow == 5);
    CHECK(found.nFileSizeHigh == 0);
    FindClose(search);
    const auto alias = (dir / "destination.BIN").string();
    CHECK(GetFileAttributesA(alias.c_str()) != INVALID_FILE_ATTRIBUTES);
    File file{CreateFileA(alias.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    REQUIRE(file.value != INVALID_HANDLE_VALUE);
    char bytes[16]{};
    DWORD count = 0;
    REQUIRE(ReadFile(file.value, bytes, sizeof(bytes), &count, nullptr));
    CHECK(count == 5);
    CHECK(std::string(bytes, count) == "hello");
    REQUIRE(ReadFile(file.value, bytes, sizeof(bytes), &count, nullptr));
    CHECK(count == 0);
}

// CopyFile onto the source itself, or onto another name for the same file, must fail and leave the bytes alone: the
// POSIX shim opened the destination with O_TRUNC first, erasing the source it was about to read.
TEST_CASE("platform/CopyFile refuses to copy a file onto itself and keeps its bytes")
{
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("mc2-copyself-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(dir);
    struct Cleanup { fs::path dir; ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); } } cleanup{dir};
    const auto source = dir / "source.bin", copy = dir / "copy.bin";
    { std::ofstream out(source, std::ios::binary); out << "payload"; }
    const auto slurp = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };

    CHECK_FALSE(CopyFile(source.string().c_str(), source.string().c_str(), FALSE));
    CHECK(slurp(source) == "payload");

    { std::ofstream out(copy, std::ios::binary); out << "a much longer old destination"; }
    CHECK(CopyFile(source.string().c_str(), copy.string().c_str(), FALSE));
    CHECK(slurp(copy) == "payload");
    CHECK(slurp(source) == "payload");
#ifndef _WIN32
    const auto alias = dir / "alias.bin";
    fs::create_hard_link(source, alias);
    CHECK_FALSE(CopyFile(source.string().c_str(), alias.string().c_str(), FALSE));
    CHECK(slurp(source) == "payload");
#endif
}

// The VFS and mod-index walks read type, size and time from ListDirectory instead of one QueryPath per entry: the listing has to
// report exactly what the glob + per-path query did (same names, order, types, sizes and times), with or without a trailing slash.
TEST_CASE("platform/ListDirectory matches GlobLooseFiles plus QueryPath per entry")
{
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("mc2-listdir-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(dir / "Sub dir" / "deeper");
    struct Cleanup { fs::path dir; ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); } } cleanup{dir};
    { std::ofstream out(dir / "b.txt", std::ios::binary); out << "abc"; }
    { std::ofstream out(dir / "A.dat", std::ios::binary); }
    { std::ofstream out(dir / ".modindex-cache", std::ios::binary); out << "x"; }
    { std::ofstream out(dir / fs::path(u8"münze.fit"), std::ios::binary); out << std::string(70000, 'z'); }
    { std::ofstream out(dir / "Sub dir" / "inner.tgl", std::ios::binary); out << "12345"; }

    const std::string base = dir.string() + "/";
    for (const std::string& query : {base, dir.string()}) {
        const auto listed = mc2::platform::ListDirectory(query.c_str());
        const auto names = mc2::platform::GlobLooseFiles(base.c_str(), "*");
        REQUIRE(listed.size() == names.size());
        REQUIRE(listed.size() == 5);
        for (size_t i = 0; i < names.size(); ++i) {
            CAPTURE(names[i]);
            CHECK(listed[i].name == names[i]);
            mc2::platform::PathInfo info{};
            REQUIRE(mc2::platform::QueryPath((base + names[i]).c_str(), &info));
            CHECK(listed[i].info.type == info.type);
            CHECK(listed[i].info.size == info.size);
            CHECK(listed[i].info.modified == info.modified);
        }
    }
    const auto listed = mc2::platform::ListDirectory(base.c_str());
    const auto sub = std::find_if(listed.begin(), listed.end(), [](const auto& e) { return e.name == "Sub dir"; });
    REQUIRE(sub != listed.end());
    CHECK(sub->info.type == mc2::platform::PathType::Directory);
    const auto big = std::find_if(listed.begin(), listed.end(), [](const auto& e) { return e.name.ends_with("nze.fit"); });
    REQUIRE(big != listed.end());
    CHECK(big->info.size == 70000);
    CHECK(mc2::platform::ListDirectory((base + "missing/").c_str()).empty());
}

TEST_CASE("platform/S_strncmp orders both ways (vehicle-chassis false positive)")
{
    CHECK(S_strncmp("Fusion Engine", "vehicle", 7) != 0);   // 'F' < 'v' used to compare equal
    CHECK(S_strncmp("1", "vehicle", 7) < 0);
    CHECK(S_strncmp("zeta", "vehicle", 7) > 0);
    CHECK(S_strncmp("vehicle sensors", "vehicle", 7) == 0);
    CHECK(S_strncmp("abd", "abc", 100) > 0);
    CHECK(S_strncmp("abc", "abcd", 100) < 0);                // strict prefix
    CHECK(S_strncmp("abcd", "abc", 100) > 0);
    CHECK(S_strncmp("", "a", 100) < 0);
    CHECK(S_strncmp("veh", "vehicle", 7) < 0);               // prefix shorter than n
    CHECK(S_strncmp("", "vehicle", 7) < 0);
    CHECK(S_strncmp("vehicle", "veh", 7) > 0);
    CHECK(S_strncmp("zzz", "aaa", 0) == 0);                  // n == 0 compares nothing
    CHECK(S_strncmp("vehicle", "vehicle", 100) == 0);        // n longer than both strings
    CHECK(S_strncmp("abc", "abd", 100) < 0);
    CHECK(S_strncmp("Vehicle", "vehicle", 7) < 0);           // case sensitive ('V' < 'v')
    CHECK(S_strncmp("vehicle", "Vehicle", 7) > 0);
    CHECK(S_strncmp("\xe9", "a", 100) > 0);                  // unsigned char ordering
}

// The rest of the shim headers. <cstring> is for _strdup on Windows.
#include <cstring>
#include "platform_mbstring.h"
#if !defined(NOMINMAX) || defined(min) || defined(max)
#error "platform_windows.h must keep min and max free for std::min and std::max"
#endif

TEST_CASE("platform/S_stricmp and S_strnicmp ignore case and fold to lower case")
{
    CHECK(S_stricmp("ABC", "abc") == 0);
    CHECK(S_stricmp("abc", "abd") < 0);
    CHECK(S_stricmp("a", "") > 0);
    CHECK(S_stricmp("_", "A") < 0);                          // '_' lies between the upper and the lower case letters
    CHECK(S_strnicmp("VehicleX", "vehicleY", 7) == 0);
    CHECK(S_strnicmp("zzz", "aaa", 0) == 0);
    CHECK(S_strnicmp("ab", "ABC", 3) < 0);
}

TEST_CASE("platform/S_strlwr and S_strupr change the case in place")
{
    char name[] = "MiXeD_42.FIT";
    CHECK((S_strlwr(name) == name));
    CHECK(std::string(name) == "mixed_42.fit");
    CHECK((S_strupr(name) == name));
    CHECK(std::string(name) == "MIXED_42.FIT");
    char empty[] = "";
    CHECK(std::string(S_strlwr(empty)).empty());
    char highByte[] = "\xc9";                                // not a letter in the C locale
    CHECK(std::string(S_strlwr(highByte)) == "\xc9");
}

TEST_CASE("platform/S_snprintf truncates, terminates and returns the full length")
{
    char text[16];
    CHECK(S_snprintf(text, sizeof(text), "%s-%d", "abcd", 12) == 7);
    CHECK(std::string(text) == "abcd-12");
    CHECK(S_snprintf(text, 6, "%s-%d", "abcd", 12) == 7);
    CHECK(std::string(text) == "abcd-");
    CHECK(S_snprintf(text, 1, "%s-%d", "abcd", 12) == 7);
    CHECK(std::string(text).empty());
    CHECK(S_snprintf(nullptr, 0, "%s-%d", "abcd", 12) == 7);
}

TEST_CASE("platform/_strdup gives an independent copy that free releases")
{
    char source[] = "effects.fx";
    char* copy = _strdup(source);
    REQUIRE(copy != nullptr);
    CHECK((copy != source));
    source[0] = 'X';
    CHECK(std::string(copy) == "effects.fx");
    std::free(copy);
}

TEST_CASE("platform/byte stepping moves by one character and points into the caller's text")
{
    unsigned char text[] = "abc";
    unsigned char* const start = text;
    CHECK((_mbsinc(start) == start + 1));
    CHECK((_mbsinc(start + 2) == start + 3));
    CHECK((_mbsdec(start, start) == nullptr));
    CHECK((_mbsdec(start + 1, start) == nullptr));
    CHECK((_mbsdec(start, start + 1) == start));
    CHECK((_mbsdec(start, start + 3) == start + 2));
    *_mbsinc(start) = 'X';
    CHECK(text[1] == 'X');
    for (const int single : {0, int{'A'}, 0x7F})
        CHECK(isleadbyte(single) == 0);
#ifndef _WIN32
    // Windows follows the code page here; everywhere else a byte is always a whole character.
    for (const int high : {0x81, 0xE0, 0xFF, -1})
        CHECK(isleadbyte(high) == 0);
    const unsigned char kanji[] = {0xE9, 0x81, 0x78, 0};
    CHECK((_mbsinc(kanji) == kanji + 1));
#endif
}

TEST_CASE("platform/directory and search failures report the Win32 error codes")
{
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("mc2-errorcodes-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(dir);
    struct Cleanup { fs::path dir; ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); } } cleanup{dir};
    { std::ofstream out(dir / "only.bin"); out << "x"; }

    const auto existing = dir.string();
    const bool createdAgain = CreateDirectory(existing.c_str(), nullptr);
    const auto existingError = GetLastError();
    CHECK_FALSE(createdAgain);
    CHECK(existingError == 183);

    const auto orphan = (dir / "missing" / "child").string();
    const bool createdOrphan = CreateDirectory(orphan.c_str(), nullptr);
    const auto orphanError = GetLastError();
    CHECK_FALSE(createdOrphan);
    CHECK(orphanError == 3);

    WIN32_FIND_DATAA found{};
    const auto search = FindFirstFileA((dir / "*.bin").string().c_str(), &found);
    REQUIRE(search != INVALID_HANDLE_VALUE);
    CHECK(std::string(found.cFileName) == "only.bin");
    const bool foundMore = FindNextFileA(search, &found);
    const auto searchError = GetLastError();
    FindClose(search);
    CHECK_FALSE(foundMore);
    CHECK(searchError == 18);
}

TEST_CASE("platform/_splitpath divides a path into drive, directory, name and extension")
{
    struct Parts { std::string drive, dir, name, ext; };
    const auto split = [](const char* path) {
        char drive[16], dir[64], name[64], ext[64];
        _splitpath(path, drive, dir, name, ext);
        return Parts{drive, dir, name, ext};
    };
    const Parts full = split("C:/a/b.c.txt");
    CHECK(full.drive == "C:");
    CHECK(full.dir == "/a/");
    CHECK(full.name == "b.c");
    CHECK(full.ext == ".txt");
    const Parts dottedDir = split("a.b/c");
    CHECK(dottedDir.drive.empty());
    CHECK(dottedDir.dir == "a.b/");
    CHECK(dottedDir.name == "c");
    CHECK(dottedDir.ext.empty());
    const Parts dirOnly = split("dir/");
    CHECK(dirOnly.dir == "dir/");
    CHECK(dirOnly.name.empty());
    const Parts dotFile = split(".hidden");
    CHECK(dotFile.name.empty());
    CHECK(dotFile.ext == ".hidden");
    char name[64];
    _splitpath("dir/file.fit", nullptr, nullptr, name, nullptr);   // unwanted parts are skipped
    CHECK(std::string(name) == "file");
}

#include "../../Platform/Clock.hpp"
#include "../../Platform/Thread.hpp"
#include "../../Platform/Memory.hpp"
#include "../../Platform/Process.hpp"
#include <atomic>
namespace { std::atomic<int> platformWorkerRan{0};
void platformWorker() { mc2::platform::GuardThreadStack(); ++platformWorkerRan; } }
TEST_CASE("platform/services counter units memory and native worker") {
    const auto before = mc2::platform::Counter();
    const auto frequency = mc2::platform::CounterFrequency();
    REQUIRE(frequency > 0);
    mc2::platform::SleepNanoseconds(2000000);
    CHECK(mc2::platform::Counter() > before);
    CHECK(mc2::platform::CurrentThreadId() != 0);
    CHECK(mc2::platform::QueryProcessMemory().workingSet > 0);
    const int ran = platformWorkerRan;
    auto worker = mc2::platform::StartThread(platformWorker, 8u << 20);
    REQUIRE(worker != nullptr);
    mc2::platform::JoinThread(worker);
    CHECK(platformWorkerRan == ran + 1);
}
TEST_CASE("platform/services background process exit and launch failure") {
    const auto log = (std::filesystem::temp_directory_path() / "mc2-platform-child log.txt").string();
#ifdef _WIN32
    const std::vector<std::string> args{"cmd.exe", "/c", "exit 7"};
#else
    const std::vector<std::string> args{"/bin/sh", "-c", "exit 7"};
#endif
    auto child = mc2::platform::SpawnBackground(args, log.c_str(), true, true);
    REQUIRE(child.errorCode == 0);
    REQUIRE(child.process != nullptr);
    const auto result = mc2::platform::PollProcess(child, 5000);
    mc2::platform::CancelProcess(child);
    REQUIRE(result.has_value());
    CHECK(*result == 7);
    auto missing = mc2::platform::SpawnBackground({"mc2-nonexistent-tool-3c9a"}, log.c_str(), true, true);
    CHECK(missing.errorCode != 0);
    CHECK(missing.process == nullptr);
    mc2::platform::CancelProcess(missing);
    std::filesystem::remove(log);
}
