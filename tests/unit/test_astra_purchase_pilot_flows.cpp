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

TEST_CASE("a failed rules-switch scratch save is closed and removed before the notice, only when its name was found free") {
    const std::string body = slice(readSource("code/mechbayscreen_update.cpp"), "nothing was switched", "noticeOpen = true;");
    REQUIRE(!body.empty());
    CHECK(has(body, "file.close();"));
    CHECK(has(body, "if ( freeName )"));
    CHECK(has(body, "RemovePath("));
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

TEST_CASE("astra #1584: pilot row skills truncate like the detail panel") {
    const std::string body = slice(readSource("code/logisticspilotlistbox.cpp"), "char secondLine[160];", "rankText.setText(secondLine);");
    REQUIRE(!body.empty());
    CHECK(has(body, "\"{}  Gunnery {:d}  Piloting {:d}\""));
    CHECK(has(body, "static_cast<long>(pPilot->getGunnery())"));
    CHECK(has(body, "static_cast<long>(pPilot->getPiloting())"));
    CHECK(!has(body, "{:.0f}"));
}
