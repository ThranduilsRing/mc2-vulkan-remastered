#include "doctest.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#include "Platform/FolderLock.hpp"
#include "Platform/Process.hpp"

extern std::string test_self_exe;

namespace {
using mc2::platform::FolderLock;

struct TempFolder {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("mc2-folder-lock-" + std::to_string(mc2::platform::ProcessId()));
    TempFolder() { std::filesystem::remove_all(path); std::filesystem::create_directories(path); }
    ~TempFolder() { std::error_code ec; std::filesystem::remove_all(path, ec); }
};
}

TEST_CASE("folder lock: one owner per folder in a process") {
    TempFolder folder;
    auto first = FolderLock::take(folder.path);
    REQUIRE(first.status() == FolderLock::Status::Acquired);
    CHECK(FolderLock::take(folder.path).status() == FolderLock::Status::Busy);
    FolderLock moved = std::move(first);   // the lock travels with the object
    CHECK(moved.held());
    CHECK(FolderLock::take(folder.path).status() == FolderLock::Status::Busy);
    moved = FolderLock();
    CHECK(FolderLock::take(folder.path).held());
    CHECK(std::filesystem::exists(folder.path / "running.lock"));   // the file stays, only the OS lock goes
}

TEST_CASE("folder lock: a missing folder is unavailable, not busy") {
    TempFolder folder;
    CHECK(FolderLock::take(folder.path / "no" / "such").status() == FolderLock::Status::Unavailable);
}

TEST_CASE("folder lock: the busy and unavailable messages name a non-ANSI folder") {
    const auto folder = std::filesystem::u8path("/users/\xD0\x94\xD0\xBC\xD0\xB8\xD1\x82\xD1\x80\xD0\xB8\xD0\xB9");
    const std::string name = "\xD0\x94\xD0\xBC\xD0\xB8\xD1\x82\xD1\x80\xD0\xB8\xD0\xB9";
    CHECK(mc2::platform::folderBusyLine(folder).find(name) != std::string::npos);
    CHECK(mc2::platform::folderUnavailableLine(folder).find(name) != std::string::npos);
}

TEST_CASE("folder lock: a killed owner leaves nothing behind") {
    TempFolder folder;
    const auto log = (folder.path / "child.log").string();
    auto child = mc2::platform::SpawnBackground({test_self_exe, "--folder-lock-child=" + folder.path.string()}, log.c_str(), false, true);
    REQUIRE(child.errorCode == 0);
    const auto ready = folder.path / "ready";
    for (int i = 0; i < 500 && !std::filesystem::exists(ready); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    REQUIRE(std::filesystem::exists(ready));
    CHECK(FolderLock::take(folder.path).status() == FolderLock::Status::Busy);
    mc2::platform::CancelProcess(child);   // kills the child; the exit itself arrives a moment later
    bool freed = false;
    for (int i = 0; i < 250 && !freed; ++i) {
        freed = FolderLock::take(folder.path).held();
        if (!freed) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(freed);
}
