// Pins the text gos_GetFormattedDate and gos_GetFormattedTime return for explicit arguments.
#include "doctest.h"
#include "GameOS/gameos/clock_text.h"

#include <string>

namespace {
std::string date(unsigned d, unsigned m, unsigned y)
{
    char buf[16];
    mc2::clock_text::short_date(buf, sizeof buf, d, m, y);
    return buf;
}
std::string time_of(unsigned h, unsigned m, unsigned s)
{
    char buf[16];
    mc2::clock_text::clock_time(buf, sizeof buf, h, m, s);
    return buf;
}
}

TEST_CASE("clock_text: short date is day/month/year, zero padded") {
    CHECK(date(5, 3, 2024) == "05/03/2024");
    CHECK(date(31, 12, 1999) == "31/12/1999");
    CHECK(date(1, 1, 7) == "01/01/0007");
    CHECK(date(0, 0, 0) == "00/00/0000");
}

TEST_CASE("clock_text: out-of-range fields collapse to zero") {
    CHECK(date(99, 99, 9999) == "99/99/9999");
    CHECK(date(100, 1, 2000) == "00/01/2000");
    CHECK(date(1, 100, 2000) == "01/00/2000");
    CHECK(date(1, 1, 10000) == "01/01/0000");
    CHECK(date(65535, 65535, 65535) == "00/00/0000");  // the WORD default of -1
}

TEST_CASE("clock_text: time is hour:minute:second, zero padded") {
    CHECK(time_of(9, 5, 3) == "09:05:03");
    CHECK(time_of(23, 59, 59) == "23:59:59");
    CHECK(time_of(0, 0, 0) == "00:00:00");
    CHECK(time_of(99, 99, 99) == "99:99:99");
    CHECK(time_of(100, 60, 65535) == "00:60:00");
}
