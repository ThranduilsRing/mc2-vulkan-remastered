// HUNT-028 C03 / HUNT-027 09,10: fixed char members take bounded, always-terminated text.
#include "doctest.h"
#include "../../code/bounded_text.h"

#include <cstring>
#include <string>

TEST_CASE("formatTruncated: the shipped mech name format fits a short name unchanged") {
    char longName[35];
    CHECK(mc2::text::formatTruncated(longName, "%s %.0ft 'Mech", "Atlas", 100.0f));
    CHECK(std::strcmp(longName, "Atlas 100t 'Mech") == 0);
}

TEST_CASE("formatTruncated: a 30-char mod name at 75 t is cut to 34 bytes plus NUL, no overrun") {
    struct { char longName[35]; char guard[8]; } s;
    std::memset(s.guard, 'G', sizeof s.guard);
    CHECK_FALSE(mc2::text::formatTruncated(s.longName, "%s %.0ft 'Mech", "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123", 75.0f));
    CHECK(std::strlen(s.longName) == 34);
    CHECK(std::strncmp(s.longName, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123 75t ", 34) == 0);
    for (char c : s.guard) CHECK(c == 'G');
}

TEST_CASE("copyTruncated: variant name longer than 63 bytes is cut and terminated; null source yields empty") {
    char dst[64];
    std::memset(dst, 'x', sizeof dst);
    const std::string longName(200, 'v');
    CHECK_FALSE(mc2::text::copyTruncated(dst, longName.c_str()));
    CHECK(std::strlen(dst) == 63);
    CHECK(mc2::text::copyTruncated(dst, "Short"));
    CHECK(std::strcmp(dst, "Short") == 0);
    CHECK(mc2::text::copyTruncated(dst, ""));
    CHECK(dst[0] == '\0');
}
