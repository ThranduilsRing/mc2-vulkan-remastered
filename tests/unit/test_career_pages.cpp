#include "doctest.h"
#include "career_pages.h"

using namespace mc2::career;

namespace {
int pressed = 0;
std::vector<std::string> otherLines() { return {"other"}; }
const char* otherLabel() { return "OTHER"; }
Action otherPrimary() { ++pressed; return Action::trip; }
void otherCancel() { pressed += 10; }
void otherOrder() { pressed += 100; }

const Page testTable[] = {
    {"classic", previewLines, previewPrimaryLabel, previewCancelLabel, previewOrderLabel, previewPrimary, previewCancelPress, previewOrderPress},
    {"other", otherLines, otherLabel, otherLabel, otherLabel, otherPrimary, otherCancel, otherOrder},
};
}  // namespace

TEST_CASE("Career pages: an unknown name is refused and the page stays") {
    pageName().clear();
    CHECK_FALSE(openPage("nothing", testTable));
    CHECK(page(testTable).name == "classic");
    CHECK_FALSE(openPage("nothing"));
    CHECK(page().name == "classic");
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
    CHECK(page(testTable).lines == previewLines);
    CHECK(page(testTable).pressOrder == previewOrderPress);
    pageName().clear();
}
