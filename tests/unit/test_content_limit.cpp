#include "doctest.h"
#include "content_limit.h"
#include "inifile.h"
#include <cstring>
#include <string>

using namespace mc2::content;

TEST_CASE("content_limit/in range, below, above") {
    resetMission();
    CHECK(limit<long>(5, 0, 10, Kind::Texture, "a.fit", "Count") == 5);
    CHECK(limit<long>(0, 0, 10, Kind::Texture, "a.fit", "Count") == 0);
    CHECK(limit<long>(10, 0, 10, Kind::Texture, "a.fit", "Count") == 10);
    CHECK(count(Kind::Texture) == 0);
    CHECK(limit<long>(-1, 0, 10, Kind::Texture, "a.fit", "Count") == 0);
    CHECK(limit<long>(2147483647L, 0, 10, Kind::Texture, "a.fit", "Count") == 10);
    CHECK(limit<unsigned long>(4294967295UL, 0, 256, Kind::Texture, "a.fit", "Count") == 256);
    CHECK(count(Kind::Texture) == 3);
    resetMission();
}

TEST_CASE("content_limit/the message names file and key, once") {
    resetMission();
    CHECK(limit<long>(99, 0, 3, Kind::Sound, "snd.fit", "NumBites") == 3);
    CHECK(limit<long>(99, 0, 3, Kind::Sound, "snd.fit", "NumBites") == 3);
    CHECK(count(Kind::Sound) == 1);
    CHECK(limit<long>(99, 0, 3, Kind::Sound, "snd.fit", "Other") == 3);
    CHECK(count(Kind::Sound) == 2);
    resetMission();
}

TEST_CASE("content_limit/a file with no name (getFilename() == nullptr) gives the message and the safe value") {
    resetMission();
    const char* none = nullptr;
    CHECK(limit<long>(99, 0, 3, Kind::Sound, none, "NumBites") == 3);
    CHECK(limit<long>(-5, 0, 3, Kind::Sound, none, "NumBites") == 0);
    CHECK(limit<long>(2, 0, 3, Kind::Sound, none, "NumBites") == 2);
    CHECK(count(Kind::Sound) == 2);
    error(Kind::Shape, none, "no name");
    error(Kind::Shape, std::string("a.fit"), "std::string name");
    error(Kind::Shape, std::string_view("a.fit"), "view name");
    CHECK(count(Kind::Shape) == 3);
    resetMission();
}

// The count goes through the same read and check the loaders use.
static long readCheckedCount(const char* line, const char* key) {
    const std::string text = std::string("FITini\r\n[Main]\r\n") + line + "\r\nFITend\r\n";
    FitIniFile file;
    REQUIRE(file.open(text.c_str(), static_cast<int>(text.size())) == NO_ERR);
    REQUIRE(file.seekBlock("Main") == NO_ERR);
    long n = 0;
    REQUIRE(file.readIdLong(key, n) == NO_ERR);
    return limit<long>(n, 0, 1024, Kind::Texture, "colors.fit", key);
}

TEST_CASE("content_limit/NumTables read from a buffer: -1 and 2147483647") {
    resetMission();
    CHECK(readCheckedCount("l NumTables = 4", "NumTables") == 4);
    CHECK(count(Kind::Texture) == 0);
    CHECK(readCheckedCount("l NumTables = -1", "NumTables") == 0);
    CHECK(readCheckedCount("l NumTables = 2147483647", "NumTables") == 1024);
    CHECK(count(Kind::Texture) == 2);
    resetMission();
}

TEST_CASE("content_limit/NumOverlays read from a buffer: -1 and 2147483647") {
    resetMission();
    CHECK(readCheckedCount("l NumOverlays = -1", "NumOverlays") == 0);
    CHECK(readCheckedCount("l NumOverlays = 2147483647", "NumOverlays") == 1024);
    CHECK(count(Kind::Texture) == 2);
    resetMission();
}

// Unsigned counts of the mission and game system files, read from a buffer as the loaders read them.
static unsigned long readCheckedULong(const char* line, const char* key, unsigned long high) {
    const std::string text = std::string("FITini\r\n[Main]\r\n") + line + "\r\nFITend\r\n";
    FitIniFile file;
    REQUIRE(file.open(text.c_str(), static_cast<int>(text.size())) == NO_ERR);
    REQUIRE(file.seekBlock("Main") == NO_ERR);
    unsigned long n = 0;
    REQUIRE(file.readIdULong(key, n) == NO_ERR);
    return limit<unsigned long>(n, 0, high, Kind::MissionData, "mission.fit", key);
}

TEST_CASE("content_limit/NumParts, MaxRainDrops, NumRandomRPbuildings read from a buffer") {
    resetMission();
    CHECK(readCheckedULong("ul NumParts = 12", "NumParts", 4096) == 12);
    CHECK(count(Kind::MissionData) == 0);
    CHECK(readCheckedULong("ul NumParts = 4000000000", "NumParts", 4096) == 4096);
    CHECK(readCheckedULong("ul MaxRainDrops = 100000", "MaxRainDrops", 500) == 500);
    CHECK(readCheckedULong("ul NumRandomRPbuildings = 99999", "NumRandomRPbuildings", 4096) == 4096);
    CHECK(count(Kind::MissionData) == 3);
    resetMission();
}
