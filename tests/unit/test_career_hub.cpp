// Trigger: code/career_preview.h (the career hub helpers), code/career_dialog.cpp (the MC2 dialog) and their calls in code/mainmenu.cpp. GAMEPLAY-18.7 career B4: Pick and Launch
// are live behind CareerPreview and go through the LogisticsData career adapter only. The dialog needs the engine and the engine, so these
// pins read the source; the adapter's rules are tested in test_career_launch.cpp / test_career_debrief.cpp.
#include "doctest.h"
#include <fstream>
#include <iterator>
#include <string>

namespace {
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
std::string body(const std::string& src, const char* from) {
    const auto at = src.find(from);
    REQUIRE(at != std::string::npos);
    return src.substr(at);
}
}

TEST_CASE("Career hub: the dialog and its entry stay behind CareerPreview") {
    const std::string menu = readSource("/code/mainmenu.cpp");
    const auto entry = menu.find("mc2::career::previewEnabled() && CareerDialog::init()");
    REQUIRE(entry != std::string::npos);
    CHECK(menu.find("CareerDialog::drawEntry(", entry) - entry < 200);   // the entry is drawn only inside the gate
    CHECK(readSource("/code/career_preview.h").find("bool careerPreview") == std::string::npos);   // the flag stays the options one
}

TEST_CASE("Career hub: every action goes through the adapter, never the solo reset path or a bare state change") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action previewPrimary(");
    CHECK(hub.find("data.startCareer(") != std::string::npos);
    CHECK(hub.find("data.careerOffers()") != std::string::npos);
    CHECK(hub.find("state.accept(offers.front())") != std::string::npos);
    CHECK(hub.find("data.launchCareerContract()") != std::string::npos);
    CHECK(hub.find("data.settleCareer()") != std::string::npos);
    CHECK(hub.find("setSingleMission(") == std::string::npos);
    CHECK(hub.find("state.start(") == std::string::npos);        // a company starts with its campaign, never on its own
    CHECK(hub.find("state.launch(") == std::string::npos);       // a launch always re-qualifies through the adapter
    CHECK(hub.find("state.settle(") == std::string::npos);
    CHECK(readSource("/code/career_preview.h").find("reduxPreview") == std::string::npos);   // the unapproved placeholder source is gone
}

TEST_CASE("Career hub: a launch hands the mission to the main menu's RESTART") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action previewPrimary(");
    CHECK(hub.find("if (notice.empty()) return Action::launch;") != std::string::npos);
    const std::string dialog = readSource("/code/career_dialog.cpp");
    CHECK(dialog.find("previewPrimary( prefs.gameRules ) == mc2::career::Action::launch") != std::string::npos);
    const std::string menu = readSource("/code/mainmenu.cpp");
    const auto call = menu.find("CareerDialog::instance()->launchRequested) status = RESTART");
    CHECK(call != std::string::npos);
}

TEST_CASE("Career hub (astra r2 HIGH): a random board never offers the opening mission, whose quickstart replaces the owned lance") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action drawPreview(");
    CHECK(readSource("/code/career_preview.h").find("inline constexpr std::string_view openingMission = \"acb_carver_01\";") != std::string::npos);
    const auto offers = hub.find("data.careerOffers()");
    const auto skip = hub.find("state.order == Order::random && offer.source.mission == openingMission");
    REQUIRE(offers != std::string::npos); REQUIRE(skip != std::string::npos);
    CHECK(offers < skip);
    CHECK(skip < hub.find("ImGui::Button(\"Pick contract\")"));                                    // filtered before the pick button exists
}

TEST_CASE("Career hub (astra r2 MED): a loaded active career keeps its window when the preview preference is off") {
    const std::string src = readSource("/code/career_preview.h");
    const auto enabled = src.find("inline bool previewEnabled()");
    REQUIRE(enabled != std::string::npos);
    const std::string line = src.substr(enabled, src.find('\n', enabled) - enabled);
    CHECK(line.find("careerPreview") != std::string::npos);
    CHECK(line.find("LogisticsData::instance->career.active()") != std::string::npos);   // settlement UI stays reachable for a saved career
}
