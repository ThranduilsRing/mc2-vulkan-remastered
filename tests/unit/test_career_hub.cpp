// Trigger: code/career_preview.h (the career hub window) and its call in code/mainmenu.cpp. GAMEPLAY-18.7 career B4: Pick and Launch
// are live behind CareerPreview and go through the LogisticsData career adapter only. The window needs ImGui and the engine, so these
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

TEST_CASE("Career hub: stays behind CareerPreview and does nothing else when it is off") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action drawPreview(");
    const auto gate = hub.find("if (!previewEnabled()) { closePreview(); return Action::none; }");
    REQUIRE(gate != std::string::npos);
    CHECK(gate < hub.find("ImGui::Begin("));                    // the gate is the first thing the window does
    CHECK(readSource("/code/career_preview.h").find("bool careerPreview") == std::string::npos);   // the flag stays the options one
}

TEST_CASE("Career hub: every action goes through the adapter, never the solo reset path or a bare state change") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action drawPreview(");
    CHECK(hub.find("data.startCareer(companyName, rules)") != std::string::npos);
    CHECK(hub.find("data.careerOffers()") != std::string::npos);
    CHECK(hub.find("state.accept(offer)") != std::string::npos);
    CHECK(hub.find("data.launchCareerContract()") != std::string::npos);
    CHECK(hub.find("data.settleCareer()") != std::string::npos);
    CHECK(hub.find("setSingleMission(") == std::string::npos);
    CHECK(hub.find("state.start(") == std::string::npos);        // a company starts with its campaign, never on its own
    CHECK(hub.find("state.launch(") == std::string::npos);       // a launch always re-qualifies through the adapter
    CHECK(hub.find("state.settle(") == std::string::npos);
    CHECK(hub.find("reduxPreview") == std::string::npos);        // the unapproved placeholder source is gone from the window
}

TEST_CASE("Career hub: a launch hands the mission to the main menu's RESTART") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action drawPreview(");
    CHECK(hub.find("if (notice.empty()) action = Action::launch;") != std::string::npos);
    const std::string menu = readSource("/code/mainmenu.cpp");
    const auto call = menu.find("mc2::career::drawPreview( prefs.gameRules ) == mc2::career::Action::launch");
    REQUIRE(call != std::string::npos);
    CHECK(menu.find("status = RESTART;", call) - call < 200);   // the RESTART is right after the call
}
