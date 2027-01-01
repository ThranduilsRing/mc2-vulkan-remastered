#include "doctest.h"
#include "career_pages.h"
#include <fstream>
#include <iterator>

// The unit tier does not link the engine, so the live table (whose classic row points into the preview) is never called here: both tests run the
// same lookup over a table of their own, and the classic row is pinned by its source text.
using namespace mc2::career;

namespace {
int pressed = 0;
std::vector<std::string> firstLines() { return {"first"}; }
std::vector<std::string> otherLines() { return {"other"}; }
const char* firstLabel() { return "FIRST"; }
const char* otherLabel() { return "OTHER"; }
Action otherPrimary() { ++pressed; return Action::trip; }
void otherCancel() { pressed += 10; }
void otherOrder() { pressed += 100; }
Action firstPrimary() { return Action::none; }
void firstPress() {}

const Page testTable[] = {
    {"classic", firstLines, firstLabel, firstLabel, firstLabel, firstPrimary, firstPress, firstPress},
    {"other", otherLines, otherLabel, otherLabel, otherLabel, otherPrimary, otherCancel, otherOrder},
};
}  // namespace

TEST_CASE("Career pages: an unknown name is refused and the page stays") {
    pageName().clear();
    CHECK_FALSE(openPage("nothing", testTable));
    CHECK(page(testTable).name == "classic");
    REQUIRE(openPage("other", testTable));
    CHECK_FALSE(openPage("nothing", testTable));
    CHECK(page(testTable).name == "other");
    pageName().clear();
}

TEST_CASE("Career pages: a second page answers with its own functions and classic comes back") {
    pressed = 0;
    REQUIRE(openPage("other", testTable));
    const Page& p = page(testTable);
    CHECK(p.lines() == std::vector<std::string>{"other"});
    CHECK(std::string(p.primary()) == "OTHER");
    CHECK(std::string(p.cancel()) == "OTHER");
    CHECK(std::string(p.order()) == "OTHER");
    CHECK(p.pressPrimary() == Action::trip);
    p.pressCancel();
    p.pressOrder();
    CHECK(pressed == 111);
    REQUIRE(openPage("classic", testTable));
    CHECK(page(testTable).lines() == std::vector<std::string>{"first"});
    pageName().clear();

    std::ifstream in(std::string(MC2_REPO_ROOT) + "/code/career_pages.h", std::ios::binary);
    const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(src.find("{\"classic\", previewLines, previewPrimaryLabel, previewCancelLabel, previewOrderLabel, previewPrimary, previewCancelPress, previewOrderPress}") !=
          std::string::npos);
}
