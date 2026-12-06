#include "doctest.h"
#include "../../Platform/SaveDir.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <string>

// Trigger: Platform/SaveDir.hpp, Platform/FileSystem.cpp GetUserDataDirectory, code/mechcmd2.cpp save path setup.
TEST_CASE("save dir/a long multibyte profile path is kept whole or refused, never truncated") {
    using namespace mc2::platform;
    std::string longDir = "C:/Users/";
    while (longDir.size() < 900) longDir += "\xE3\x83\x97\xE3\x83\xAD";   // 3-byte characters
    std::array<char, kSavePathCapacity> out{};
    SUBCASE("fits: user dir + savegame tail, byte for byte") {
        REQUIRE(FormatSaveDirectory(out, longDir, {}, '/'));
        CHECK(std::string(out.data()) == longDir + "/savegame/");
    }
    SUBCASE("override replaces the whole directory") {
        REQUIRE(FormatSaveDirectory(out, longDir, "D:/saves", '/'));
        CHECK(std::string(out.data()) == "D:/saves/");
    }
    SUBCASE("a path that does not fit is refused with an empty buffer, not cut mid-character") {
        std::array<char, 64> small{};
        CHECK_FALSE(FormatSaveDirectory(small, longDir, {}, '/'));
        CHECK(small[0] == '\0');
        CHECK_FALSE(FormatSaveDirectory(small, {}, {}, '/'));
        const std::string exact(small.size() - 2, 'a');   // base + "/" + NUL does not leave room for the tail of a default path
        CHECK(FormatSaveDirectory(small, {}, exact, '/'));
        CHECK_FALSE(FormatSaveDirectory(small, {}, exact + "a", '/'));
    }
}

TEST_CASE("save dir/a directory with multibyte characters is created through the wide API") {
    namespace fs = std::filesystem;
    using namespace mc2::platform;
    const fs::path base = fs::temp_directory_path() / "mc2_save_dir_fixture";
    fs::remove_all(base);
    const std::string utf8 = base.generic_string() + "/\xE3\x83\x97\xE3\x83\xAD\xE3\x83\x95/savegame/";
    std::error_code error;
    REQUIRE(EnsureDirectoryUtf8(utf8, error));
    CHECK(fs::is_directory(Utf8Path(utf8)));
    CHECK(EnsureDirectoryUtf8(utf8, error));   // already present is success
    std::ofstream(Utf8Path(utf8 + "a.fit")) << "x";
    CHECK(fs::exists(Utf8Path(utf8 + "a.fit")));
    // A file in the way is a failure the caller can see.
    const std::string blocked = utf8 + "a.fit/sub";
    CHECK_FALSE(EnsureDirectoryUtf8(blocked, error));
    CHECK(error);
    fs::remove_all(base);
}
