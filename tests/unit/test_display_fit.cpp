#include "doctest.h"
#include "RenderCore/DisplayFit.h"

using namespace mc2::displayfit;

namespace {
std::vector<Mode> advertised() {
    return { {4096, 2160, 32}, {3840, 2160, 32}, {2560, 1440, 32}, {1920, 1080, 32}, {1280, 720, 32}, {1024, 768, 32} };
}
}

TEST_CASE("display fit: a 4096x2160 mode is dropped on a 3840x2160 desktop") {
    auto modes = advertised();
    filterToDisplay(modes, 3840, 2160);
    REQUIRE(modes.size() == 5);
    CHECK(modes.front().w == 3840);
    for (const Mode& m : modes) CHECK((m.w <= 3840 && m.h <= 2160));
}
TEST_CASE("display fit: the native size and everything smaller stay, 4096 stays on a 4096 desktop") {
    auto modes = advertised();
    filterToDisplay(modes, 4096, 2160);
    CHECK(modes.size() == 6);
    auto small = advertised();
    filterToDisplay(small, 1920, 1080);
    REQUIRE(small.size() == 3);
    CHECK(small.front().w == 1920);
}
TEST_CASE("display fit: a taller-than-display mode is dropped too, an unknown display filters nothing") {
    std::vector<Mode> modes = { {1920, 1200, 32}, {1920, 1080, 32} };
    filterToDisplay(modes, 1920, 1080);
    CHECK(modes.size() == 1);
    auto all = advertised();
    filterToDisplay(all, 0, 0);
    CHECK(all.size() == 6);
    // Nothing fits (tiny desktop): the list is left as it was rather than emptied.
    auto none = advertised();
    filterToDisplay(none, 320, 200);
    CHECK(none.size() == 6);
}
TEST_CASE("display fit: startup keeps a saved size that fits, falls back to the largest offered otherwise") {
    const auto offered = advertised();
    auto s = chooseStartup(1920, 1080, offered, 3840, 2160);
    CHECK((s.w == 1920 && s.h == 1080 && !s.fellBack));
    s = chooseStartup(4096, 2160, offered, 3840, 2160);   // the owner's case
    CHECK((s.w == 3840 && s.h == 2160 && s.fellBack));
    s = chooseStartup(4096, 2160, offered, 4096, 2160);   // a real 4096 display keeps it
    CHECK((s.w == 4096 && s.h == 2160 && !s.fellBack));
    s = chooseStartup(4096, 2160, offered, 2560, 1440);
    CHECK((s.w == 2560 && s.h == 1440 && s.fellBack));
    s = chooseStartup(4096, 2160, {}, 3840, 2160);        // no mode list: the desktop size
    CHECK((s.w == 3840 && s.h == 2160 && s.fellBack));
    s = chooseStartup(4096, 2160, offered, 0, 0);         // unknown display (harness): untouched
    CHECK((s.w == 4096 && s.h == 2160 && !s.fellBack));
}
