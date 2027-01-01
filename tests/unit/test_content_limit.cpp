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
    CHECK(count(Kind::Texture) == 1);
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

// The count goes through the same read and check the loaders use.
static long readCheckedCount(const char* text, const char* key) {
    FitIniFile file;
    REQUIRE(file.open(text, static_cast<int>(std::strlen(text))) == NO_ERR);
    REQUIRE(file.seekBlock("Main") == NO_ERR);
    long n = 0;
    REQUIRE(file.readIdLong(key, n) == NO_ERR);
    return limit<long>(n, 0, 1024, Kind::Texture, "colors.fit", key);
}

TEST_CASE("content_limit/NumTables read from a buffer: -1 and 2147483647") {
    resetMission();
    CHECK(readCheckedCount("[Main]\nNumTables = 4\n", "NumTables") == 4);
    CHECK(count(Kind::Texture) == 0);
    CHECK(readCheckedCount("[Main]\nNumTables = -1\n", "NumTables") == 0);
    CHECK(readCheckedCount("[Main]\nNumTables = 2147483647\n", "NumTables") == 1024);
    CHECK(count(Kind::Texture) == 2);
    resetMission();
}

TEST_CASE("content_limit/NumOverlays read from a buffer: -1 and 2147483647") {
    resetMission();
    CHECK(readCheckedCount("[Main]\nNumOverlays = -1\n", "NumOverlays") == 0);
    CHECK(readCheckedCount("[Main]\nNumOverlays = 2147483647\n", "NumOverlays") == 1024);
    CHECK(count(Kind::Texture) == 2);
    resetMission();
}
