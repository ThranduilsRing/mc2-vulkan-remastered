// tests/unit/test_astra_purchase_pilot_flows.cpp
//
// Astra HIGH triage 12-19 (purchase / pilot / career flows). The screens are not linkable offline, so each call site is pinned by
// reading the source slice it lives in (same method as test_logistics_ui_ub_guards.cpp); each case is red on the pre-fix source.
#include "doctest.h"

#include <fstream>
#include <sstream>
#include <string>

#ifndef MC2_REPO_ROOT
#error "MC2_REPO_ROOT must be defined by the build"
#endif

namespace {
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + rel, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
// Text from `begin` up to the next `end` after it (or the file end). Empty when `begin` is missing, so a moved function fails loud.
std::string slice(const std::string& text, const char* begin, const char* end) {
    const size_t a = text.find(begin);
    if (a == std::string::npos) return {};
    const size_t b = end ? text.find(end, a + 1) : std::string::npos;
    return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}
bool has(const std::string& s, const char* needle) { return s.find(needle) != std::string::npos; }
}

TEST_CASE("astra #89: purchase cancel restores the snapshot colors onto the re-added mechs") {
    const std::string body = slice(readSource("code/mechpurchasescreen.cpp"), "void MechPurchaseScreen::end()", "inventoryListBox.removeAllItems");
    REQUIRE(!body.empty());
    CHECK(has(body, "setColors("));
}

TEST_CASE("astra #90: purchase cancel returns the opening balance, never a sale credit for a free purchase") {
    const std::string body = slice(readSource("code/mechpurchasescreen.cpp"), "void MechPurchaseScreen::end()", "inventoryListBox.removeAllItems");
    REQUIRE(!body.empty());
    CHECK(has(body, "openingCBills"));
    CHECK(has(body, "addCBills("));
    const std::string begin = slice(readSource("code/mechpurchasescreen.cpp"), "void MechPurchaseScreen::begin()", "fillStorageList");
    CHECK(has(begin, "openingCBills ="));
}

TEST_CASE("astra #80: the rules-switch scratch save never reuses an existing file name") {
    const std::string body = slice(readSource("code/mechbayscreen_update.cpp"), "layerSelectionDiffers( before.mods", "bool written =");
    REQUIRE(!body.empty());
    CHECK(!has(body, "\"rules-switch\", \".fit\""));
    CHECK(has(body, "exists("));
}

TEST_CASE("astra #143: removing a pilot never lists an unavailable (auto vehicle) pilot") {
    const std::string body = slice(readSource("code/pilotreadyscreen.cpp"), "void PilotReadyScreen::removeSelectedPilot()", "pilotListBox.SelectItem( newIndex )");
    REQUIRE(!body.empty());
    CHECK(has(body, "isAvailable()"));
}

TEST_CASE("astra #145: ActivePilotListItem::update() can finish the pilot, so a SPACE burst of update() completes it") {
    const std::string body = slice(readSource("code/pilotreviewarea.cpp"), "ActivePilotListItem::update()", "ActivePilotListItem::flashTime()");
    REQUIRE(!body.empty());
    CHECK(has(body, "bDone = true"));
}

TEST_CASE("astra #144: a click on the frame the list box opens a promotion is not a Done click") {
    const std::string body = slice(readSource("code/pilotreviewarea.cpp"), "buttons[i].update();", "buttons[0].disable");
    REQUIRE(!body.empty());
    const std::string cond = slice(body, "if ( buttons[i].pointInside", "{");
    CHECK(has(cond, "!s_curPromotion"));
}

TEST_CASE("astra #14: the career qualification cache is revalidated against the mission file digests") {
    const std::string body = slice(readSource("code/career_content.cpp"), "std::vector<Qualified> qualifyMounted(const Ground& ground)", "Qualified qualifyMountedMission");
    REQUIRE(!body.empty());
    CHECK(has(body, "factsStale("));
}

namespace {
namespace pilot_list_scroll_test {
// The old slice asserts a nonempty list here; retain that precondition in the harness.
void gosASSERT(bool nonempty) { REQUIRE(nonempty); }
struct Item {
    float topY, bottomY;
    float top() const { return topY; }
    float bottom() const { return bottomY; }
};
struct ScrollBar {
    float max = -1;   // -1: never set
    float height() const { return 150; }
    void SetScrollMax(float newMax) { max = newMax; }
};
void afterAdd(ScrollBar* scrollBar, Item** items, int itemCount) {
    if (true)
    {
#include "pilot_list_scroll.inc"
    }
}
float scrollMax(float firstTop, float lastBottom, int itemCount) {
    Item first{firstTop, firstTop + 10}, last{lastBottom - 10, lastBottom};
    Item* items[] = {&first, &last, &last};
    ScrollBar bar;
    afterAdd(&bar, items, itemCount);
    return bar.max;
}
}
}

TEST_CASE("pilot review: the scroll range follows the listed pilots on every second entry") {
    using namespace pilot_list_scroll_test;
    CHECK(scrollMax(30, 230, 2) == 50);
    CHECK(scrollMax(30, 130, 2) == 0);
    CHECK(scrollMax(30, 230, 3) == -1);
    Item only{0, 200};
    Item* items[] = {&only, &only};
    afterAdd(nullptr, items, 2);   // no scroll bar: nothing to set
}
