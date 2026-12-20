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

TEST_CASE("Career hub (astra r3 HIGH): the opening mission is excluded at generation, acceptance and launch, not only at draw time") {
    const std::string hub = readSource("/code/career_preview.h");
    CHECK(hub.find("openingMission") == std::string::npos);                    // no draw-time patch: the board itself never holds it
    CHECK(readSource("/code/career_state.h").find("inline constexpr std::string_view openingMission = \"acb_carver_01\";") != std::string::npos);
    CHECK(readSource("/code/career_contracts.h").find("!randomExcludes(state.order, source.mission)") != std::string::npos);
    CHECK(readSource("/code/career_launch.h").find("randomExcludes(s.order, frozen.mission)") != std::string::npos);
    const std::string boot = readSource("/code/mainmenu.cpp");
    CHECK(boot.find("data.careerOffers()") != std::string::npos);               // the boot hook takes the generated board
}

TEST_CASE("Career hub (astra r3 HIGH): a loaded career between missions returns to the hub, never the stock logistics") {
    const std::string src = readSource("/code/career_preview.h");
    const auto fn = src.find("inline bool loadReachesHub()");
    REQUIRE(fn != std::string::npos);
    const std::string reach = src.substr(fn, src.find("What the window asks", fn) - fn);
    for (const char* phase : {"Phase::board", "Phase::ready", "Phase::debrief", "Phase::settled"}) CHECK(reach.find(phase) != std::string::npos);
    CHECK(reach.find("Phase::deployed") == std::string::npos);                 // a deployed contract keeps the stock RESTART
    const std::string menu = readSource("/code/mainmenu.cpp");
    const auto load = menu.find("else if ( mc2::career::loadReachesHub() )");
    REQUIRE(load != std::string::npos);
    const std::string hubBranch = menu.substr(load, menu.find("status = RESTART;", load) - load);
    CHECK(hubBranch.find("setDrawBackground( true );") != std::string::npos);   // the career window draws only on the background menu
    CHECK(hubBranch.find("mc2::career::previewOpen = true;") != std::string::npos);
    const auto boot = menu.find("boot-load-save: loaded {}");
    REQUIRE(boot != std::string::npos);
    CHECK(menu.find("mc2::career::loadReachesHub()", boot) - boot < 200);        // the boot-load hook routes the same way
}

TEST_CASE("Career hub (astra r3 MED): every successful hub transaction is autosaved") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline void drawHiring(");
    std::size_t count = 0;
    for (auto at = hub.find("data.autosaveCareerHub();"); at != std::string::npos; at = hub.find("data.autosaveCareerHub();", at + 1)) ++count;
    CHECK(count == 5);                                                          // hire, sell vehicle, sell mech, jump, settle
    for (const char* kind : {"joined the company.", "Sold a {} for {} C-Bills.", "Sold a {}.", "Arrived at {}.", "Contract settled."}) {
        const auto at = hub.find(kind);
        REQUIRE(at != std::string::npos);
        CHECK(hub.find("data.autosaveCareerHub();", at) - at < 120);            // inside the success branch, right after the notice
    }
    const std::string adapter = readSource("/code/logisticsdata_career.cpp");
    const auto save = adapter.find("bool LogisticsData::autosaveCareerHub()");
    REQUIRE(save != std::string::npos);
    CHECK(adapter.find("mc2::saveStaged(", save) != std::string::npos);          // staged: a failed write keeps the previous save
}

TEST_CASE("Career hub (astra r2 MED): a loaded active career keeps its window when the preview preference is off") {
    const std::string src = readSource("/code/career_preview.h");
    const auto enabled = src.find("inline bool previewEnabled()");
    REQUIRE(enabled != std::string::npos);
    const std::string line = src.substr(enabled, src.find('\n', enabled) - enabled);
    CHECK(line.find("careerPreview") != std::string::npos);
    CHECK(line.find("LogisticsData::instance->career.active()") != std::string::npos);   // settlement UI stays reachable for a saved career
}
