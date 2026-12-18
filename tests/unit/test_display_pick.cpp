#include "doctest.h"
#include "GameOS/gameos/gos_display_pick.h"

using namespace mc2::displaypick;

TEST_CASE("display pick: a saved name that matches picks that display") {
    const Result r = pick({"DELL U2723QE", "LG ULTRAGEAR"}, "LG ULTRAGEAR");
    CHECK(r.index == 1);
    CHECK_FALSE(r.fellBack);
}
TEST_CASE("display pick: a name that is not attached falls back to the primary display and says so") {
    const Result r = pick({"DELL U2723QE"}, "LG ULTRAGEAR");
    CHECK(r.index == -1);
    CHECK(r.fellBack);
}
TEST_CASE("display pick: an empty name is the primary display with no fallback line") {
    const Result r = pick({"DELL U2723QE", "LG ULTRAGEAR"}, "");
    CHECK(r.index == -1);
    CHECK_FALSE(r.fellBack);
    CHECK(pick({}, "").index == -1);
}
