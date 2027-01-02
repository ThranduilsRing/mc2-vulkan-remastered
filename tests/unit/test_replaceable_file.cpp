// A whole file replaced through a scratch file (Platform WriteStagedFile).
#include "doctest.h"
#include "Platform/NativeFile.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>

namespace {
namespace fs = std::filesystem;

// Only a directory this instance created itself is removed: a name already taken is skipped, never adopted.
struct Folder {
    fs::path path;
    // `firstCandidate` is a test seam: the name tried before the clock-derived ones.
    explicit Folder(const fs::path& firstCandidate = {}) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0;; ++attempt) {
            path = attempt == 0 && !firstCandidate.empty() ? firstCandidate
                 : fs::temp_directory_path() / ("mc2_replaceable_" + std::to_string(stamp) + "_" + std::to_string(attempt));
            std::error_code ec;
            if (fs::create_directory(path, ec)) return;
        }
    }
    ~Folder() { std::error_code ignored; fs::remove_all(path, ignored); }
};

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

const char* write(const fs::path& p, const std::string& text) {
    return mc2::platform::WriteStagedFile(p, std::span(reinterpret_cast<const unsigned char*>(text.data()), text.size()));
}

size_t entries(const fs::path& dir) { return static_cast<size_t>(std::distance(fs::directory_iterator(dir), fs::directory_iterator())); }
}

TEST_CASE("ReplaceableFile/a missing folder as destination fails and creates nothing") {
    Folder dir;
    CHECK(write(dir.path / "absent" / "f.txt", "abc") != nullptr);
    CHECK_FALSE(fs::exists(dir.path / "absent"));
    CHECK(entries(dir.path) == 0);
}

TEST_CASE("ReplaceableFile/a link is followed and its target replaced") {
    Folder dir;
    put(dir.path / "target.txt", "old");
    std::error_code ec;
    fs::create_symlink("target.txt", dir.path / "link.txt", ec);
    if (ec) return;   // the system refuses to make links here
    CHECK(write(dir.path / "link.txt", "abc") == nullptr);
    CHECK(fs::is_symlink(dir.path / "link.txt"));
    CHECK(slurp(dir.path / "target.txt") == "abc");
}

TEST_CASE("ReplaceableFile/a dangling link is followed and its target created") {
    Folder dir;
    std::error_code ec;
    fs::create_directory(dir.path / "shared", ec);
    fs::create_symlink(fs::path("shared") / "target.txt", dir.path / "link.txt", ec);
    if (ec) return;   // the system refuses to make links here
    CHECK(write(dir.path / "link.txt", "abc") == nullptr);
    CHECK(fs::is_symlink(dir.path / "link.txt"));
    CHECK(slurp(dir.path / "shared" / "target.txt") == "abc");
}

TEST_CASE("ReplaceableFile/a read-only destination is refused and stays as it is") {
    Folder dir;
    put(dir.path / "f.txt", "old");
    fs::permissions(dir.path / "f.txt", fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read, fs::perm_options::replace);
    CHECK(write(dir.path / "f.txt", "abc") != nullptr);
    CHECK(slurp(dir.path / "f.txt") == "old");
    CHECK(entries(dir.path) == 1);
    fs::permissions(dir.path / "f.txt", fs::perms::owner_write, fs::perm_options::add);
}

TEST_CASE("FixtureFolder/preserves an occupied candidate") {
    Folder owner;
    put(owner.path / "sentinel.txt", "x");
    {
        Folder other(owner.path);
        CHECK(other.path != owner.path);
        CHECK(fs::exists(other.path));
    }
    CHECK(slurp(owner.path / "sentinel.txt") == "x");
}
