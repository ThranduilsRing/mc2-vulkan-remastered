// Trigger: code/career_preview.h (the career hub helpers), code/career_dialog.cpp (the MC2 dialog) and their calls in code/mainmenu.cpp. GAMEPLAY-18.7 career B4: Pick and Launch
// are live behind CareerPreview and go through the LogisticsData career adapter only. The dialog needs the engine and the engine, so these
// pins read the source; the adapter's rules are tested in test_career_launch.cpp / test_career_debrief.cpp.
#include "doctest.h"
#include "career_roster.h"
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
    for (auto at = hub.find("saveHub(data, notice);"); at != std::string::npos; at = hub.find("saveHub(data, notice);", at + 1)) ++count;
    CHECK(count == 8);                                                          // hire, sell vehicle, sell mech, jump, settle, start, accept, cancel
    for (const char* kind : {"joined the company.", "Sold a {} for {} C-Bills.", "Sold a {}.", "Arrived at {}.", "Contract settled."}) {
        const auto at = hub.find(kind);
        REQUIRE(at != std::string::npos);
        CHECK(hub.find("saveHub(data, notice);", at) - at < 120);            // inside the success branch, right after the notice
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

TEST_CASE("Career r4 (astra HIGH): a random company always has a starter lance; a roster that cannot deploy gets one, never an empty board") {
    using namespace mc2::career;
    const std::vector<VariantFact> catalog{{900, false, true}, {300, true, true}, {500, false, true}, {100, false, false}, {500, false, true}, {700, false, true}, {200, false, true}};
    const auto lance = pickStarterLance(catalog);
    REQUIRE(lance.size() == starterLanceSize);
    CHECK(lance == std::vector<std::size_t>{6, 2, 4, 5});                      // cheapest first, no vehicle, no hidden variant, ties in catalog order
    CHECK(pickStarterLance(std::vector<VariantFact>{{100, true, true}}).empty());   // a catalog of only vehicles gives none
    RosterFacts empty;                                                          // what startNewCampaign leaves for a company that skips the opening mission
    CHECK_FALSE(rosterDeployable(empty));
    CHECK(needsStarterLance(Order::random, empty));
    CHECK_FALSE(needsStarterLance(Order::campaign, empty));                     // campaign order keeps the authored opening mission's supply
    RosterFacts unseated; unseated.mechs = {"Hunchback/-"};
    CHECK_FALSE(rosterDeployable(unseated));                                    // a mech and no pilot to seat is still nothing to field
    unseated.pilots = {"pilot-a"};
    CHECK(rosterDeployable(unseated));
    RosterFacts seated; seated.mechs = {"Hunchback/pilot-a"};
    CHECK(rosterDeployable(seated));
    CHECK_FALSE(needsStarterLance(Order::random, seated));
}

TEST_CASE("Career r4 (astra HIGH): the adapter grants the lance at start and at the board, and offers nothing the roster cannot deploy") {
    const std::string adapter = readSource("/code/logisticsdata_career.cpp");
    const auto start = adapter.find("std::string LogisticsData::startCareer(");
    REQUIRE(start != std::string::npos);
    const auto grant = adapter.find("ensureCareerRoster();", start);
    const auto roster = adapter.find("const auto roster = careerRoster();", start);
    REQUIRE(grant != std::string::npos);
    CHECK(grant < roster);                                                      // the lance exists before the start is logged
    const auto offers = adapter.find("std::vector<mc2::career::Contract> LogisticsData::careerOffers()");
    REQUIRE(offers != std::string::npos);
    CHECK(adapter.find("ensureCareerRoster()", offers) == std::string::npos);     // the offers call runs every frame: a pure read
    const auto guard = adapter.find("!cr::rosterDeployable( careerRoster() ) ) return {};", offers);
    REQUIRE(guard != std::string::npos);
    CHECK(guard < adapter.find("RandomContractGenerator", offers));              // before any board is generated
}

TEST_CASE("Career r4 (astra HIGH): a frozen contract can be dropped until it launches") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action drawPreview(");
    const auto ready = hub.find("state.phase == Phase::ready");
    REQUIRE(ready != std::string::npos);
    const auto cancel = hub.find("data.cancelCareerContract()", ready);
    REQUIRE(cancel != std::string::npos);
    CHECK(cancel < hub.find("state.phase == Phase::debrief", ready));           // offered in the ready phase, next to Launch
    CHECK(hub.find("state.cancel(") == std::string::npos);                     // the window goes through the adapter
}

TEST_CASE("Career r4 (astra MED): the hub save has a destination after a load, and a failed save is told to the player") {
    using namespace mc2::career;
    CHECK(hubSaveStem("acb_carver_03", "acb_carver_04", "Co") == "acb_carver_03");   // a played session keeps the mission-end autosave name
    CHECK(hubSaveStem("", "acb_carver_04", "Co") == "acb_carver_04");                // a loaded career: loading cleared the last mission
    CHECK(hubSaveStem("", "", "Ember Quay Company") == "Ember Quay Company");
    CHECK(hubSaveStem("", "", "") == "career");
    const std::string adapter = readSource("/code/logisticsdata_career.cpp");
    const auto save = adapter.find("bool LogisticsData::autosaveCareerHub()");
    REQUIRE(save != std::string::npos);
    CHECK(adapter.find("hubSaveStem( getLastMission(), getCurrentMission(), career.company )", save) != std::string::npos);
    CHECK(adapter.find("if ( last.empty() ) return false;", save) == std::string::npos);   // no silent do-nothing
    const std::string hub = readSource("/code/career_preview.h");
    CHECK(hub.find("The autosave failed") != std::string::npos);
}

TEST_CASE("Career r5 (astra HIGH): the starter grant is planned from seatable pilots and never changes anything it cannot finish") {
    using namespace mc2::career;
    const std::vector<VariantFact> catalog{{900, false, true}, {500, false, true}, {200, false, true}, {700, false, true}, {300, false, true}};
    RosterFacts empty;
    CHECK(planStarterGrant(Order::random, empty, catalog, 0).empty());          // only dead/unavailable/seated pilots: change nothing
    CHECK(planStarterGrant(Order::random, empty, catalog, 2).size() == 2);      // never more mechs than pilots to seat
    CHECK(planStarterGrant(Order::random, empty, catalog, 9).size() == starterLanceSize);
    CHECK(planStarterGrant(Order::campaign, empty, catalog, 4).empty());
    RosterFacts deployable; deployable.mechs = {"Hunchback/pilot-a"};
    CHECK(planStarterGrant(Order::random, deployable, catalog, 4).empty());     // a repeat visit with a deployable roster grants nothing
    // Simulated repeated board visits: a plan is applied only when non-empty, so with no seatable pilot the inventory size stays fixed.
    RosterFacts roster; std::size_t seatable = 0;
    for (int visit = 0; visit < 1000; ++visit)
        for (std::size_t at : planStarterGrant(Order::random, roster, catalog, seatable)) { (void)at; roster.mechs.push_back("M/-"); }
    CHECK(roster.mechs.empty());
}

TEST_CASE("Career r5 (astra HIGH): the adapter filters eligible pilots and the board check runs on entry only") {
    const std::string adapter = readSource("/code/logisticsdata_career.cpp");
    const auto at = adapter.find("bool LogisticsData::ensureCareerRoster()");
    REQUIRE(at != std::string::npos);
    const std::string fn = adapter.substr(at, adapter.find("std::string LogisticsData::cancelCareerContract", at) - at);
    CHECK(fn.find("pilot.isAvailable()") != std::string::npos);
    CHECK(fn.find("getFirstAvailablePilot") == std::string::npos);
    CHECK(fn.find("planStarterGrant") < fn.find("addMechToInventory"));         // planned before any change
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action drawPreview(");
    const auto entry = hub.find("boardSeen != state.phase");
    REQUIRE(entry != std::string::npos);
    CHECK(hub.find("data.ensureCareerRoster()") > entry);
    CHECK(hub.find("data.ensureCareerRoster()", hub.find("data.ensureCareerRoster()") + 1) == std::string::npos);
}

TEST_CASE("Career r5 (astra MED): company start, contract accept and contract cancel are autosaved") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action drawPreview(");
    for (const char* kind : {"Company started on the Carver V campaign.", "Contract frozen.", "Contract dropped."}) {
        const auto at = hub.find(kind);
        REQUIRE(at != std::string::npos);
        CHECK(hub.find("saveHub(data, notice);", at) - at < 80);
    }
}
