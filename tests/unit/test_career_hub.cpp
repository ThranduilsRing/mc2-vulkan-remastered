// Trigger: code/career_preview.h (the career hub helpers), code/career_dialog.cpp (the MC2 dialog) and their calls in code/mainmenu.cpp. GAMEPLAY-18.7 career B4: Pick and Launch
// are live behind CareerPreview and go through the LogisticsData career adapter only. The dialog needs the engine and the engine, so these
// pins read the source; the adapter's rules are tested in test_career_launch.cpp / test_career_debrief.cpp.
#include "doctest.h"
#include "career_home.h"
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

TEST_CASE("Career hub: CAREER is a list row behind CareerPreview, the old loose entry is gone") {
    const std::string menu = readSource("/code/mainmenu.cpp");
    CHECK(menu.find("\"start_new_campaign\", \"career\",") != std::string::npos);   // the row directly after the first
    const auto shown = menu.find("static bool careerRowShown(");
    REQUIRE(shown != std::string::npos);
    CHECK(menu.substr(shown, 200).find("mc2::career::previewEnabled()") != std::string::npos);
    const auto first = menu.find("CareerDialog::drawEntry(");
    REQUIRE(first != std::string::npos);
    CHECK(menu.find("CareerDialog::drawEntry(", first + 1) == std::string::npos);   // only the trip button draws it
    CHECK(menu.rfind("careerTrip", first) + 300 > first);
    for (const char* fit : {"/data/defs/ui/packages/default/game/mcl_mm.fit", "/data/defs/ui/packages/legacy_imgui/game/mcl_mm.fit", "/data/defs/ui/game/legacy_imgui/mcl_mm.fit"}) {
        const std::string text = readSource(fit);
        const auto at = text.find("key = \"game.mcl_mm.button.career\"");
        REQUIRE(at != std::string::npos);
        CHECK(text.find("key = \"game.mcl_mm.button.career\"", at + 1) == std::string::npos);
    }
    CHECK(readSource("/code/career_preview.h").find("bool careerPreview") == std::string::npos);   // the flag stays the options one
}

TEST_CASE("Career hub: every action goes through the adapter, never the solo reset path or a bare state change") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action previewPrimary(");
    CHECK(hub.find("return Action::start;") != std::string::npos);   // the menu mounts the company's layers, then starts it through the adapter
    const std::string menu = readSource("/code/mainmenu.cpp");
    CHECK(menu.find("startCareerCompany(std::string(mc2::career::newCompany), mc2::career::previewOrder(), prefs.gameRules, mechlopedia, std::exchange(mc2::career::zg::startZones(), false))") != std::string::npos);
    CHECK(menu.find("startCareerCompany( bootCareer, order, prefs.gameRules, mechlopedia, zonesBoot )") != std::string::npos);   // the boot hook proves the same start
    const std::string start = body(readSource("/code/mainmenu_campaign.cpp"), "std::string startCareerCompany(");
    CHECK(start.find("data.chosenCampaign()") < start.find("switchModLayers("));   // the switch forgets which campaign the player chose
    CHECK(hub.find("data.careerOffers()") != std::string::npos);
    CHECK(hub.find("data.acceptCareerContract(shownOffer(offers))") != std::string::npos);
    CHECK(hub.find("data.launchCareerContract()") != std::string::npos);
    CHECK(hub.find("data.settleCareer()") != std::string::npos);
    CHECK(hub.find("setSingleMission(") == std::string::npos);
    CHECK(hub.find("state.start(") == std::string::npos);        // a company starts with its campaign, never on its own
    CHECK(hub.find("state.launch(") == std::string::npos);       // a launch always re-qualifies through the adapter
    CHECK(hub.find("state.settle(") == std::string::npos);
    CHECK(readSource("/code/career_preview.h").find("reduxPreview") == std::string::npos);   // the unapproved placeholder source is gone
}

TEST_CASE("Career hub: a launch hands the mission to the main menu, which enters the briefing on the home campaign and RESTARTs otherwise") {
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action previewPrimary(");
    CHECK(hub.find("if (notice.empty()) return Action::launch;") != std::string::npos);
    const std::string dialog = readSource("/code/career_dialog.cpp");
    CHECK(dialog.find("if ( action == mc2::career::Action::launch ) { launchRequested = true;") != std::string::npos);
    const std::string menu = readSource("/code/mainmenu.cpp");
    CHECK(menu.find("CareerDialog::instance()->launchRequested) status = missionEntryStatus();") != std::string::npos);
    CHECK(menu.find("isHomeCampaign() ? LogisticsScreen::SKIPONENEXT : LogisticsScreen::RESTART") != std::string::npos);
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
    const auto load = menu.find("else if ( mc2::career::loadReachesHub() && openCareerHub() )");
    REQUIRE(load != std::string::npos);
    const std::string hubBranch = menu.substr(load, menu.find("status = missionEntryStatus();", load) - load);
    CHECK(hubBranch.find("setDrawBackground( true );") != std::string::npos);   // the career window draws only on the background menu
    CHECK(menu.substr(load, 80).find("&& openCareerHub()") != std::string::npos);   // the dialog is built and opened before the window counts as open (pinned by the find above too)
    CHECK(readSource("/code/mainmenu_campaign.cpp").find("externalCopy || !mc2::rules_switch::state().repairLoad") != std::string::npos);   // repair mode never skips the slot ownership check of an outside copy
    CHECK(menu.find("loadCampaignSave(file, mechlopedia, true)") != std::string::npos);                 // and the boot load is that outside copy
    const auto boot = menu.find("boot-load-save: loaded {}");
    REQUIRE(boot != std::string::npos);
    CHECK(menu.find("mc2::career::loadReachesHub()", boot) - boot < 900);        // the boot-load hook routes the same way, after the career hook's handoff
    CHECK(menu.find("s_bootCareerHandoff = between ? 1 : 2;", boot) - boot < 700);   // with the career hook set a loaded company goes to it, not to the hub window
}

TEST_CASE("Career boot hook (2647): the length is a gate, and a loaded company is never started again") {
    const std::string menu = readSource("/code/mainmenu.cpp");
    const auto hook = menu.find("static int s_bootCareerSettled");
    REQUIRE(hook != std::string::npos);
    const std::string body = menu.substr(hook, menu.find("boot-career: FAILED", hook) - hook);
    CHECK(body.find("MC2_BOOT_CAREER_CONTRACTS") != std::string::npos);
    CHECK(body.find(">= 2") == std::string::npos);                                // the bare 2
    CHECK(body.find(">= mc2::gate::get<\"MC2_BOOT_CAREER_CONTRACTS\">()") != std::string::npos);   // the stop compares with the gate itself
    const auto limit = body.find("boot-career: done");
    REQUIRE(limit != std::string::npos);
    CHECK(body.substr(limit - 200, 200).find("s_bootCareerStopped = true") != std::string::npos);   // the limit latches: a later debrief is the player's
    const auto settle = body.find("data.settleCareer()");
    REQUIRE(settle != std::string::npos);
    CHECK(body.substr(settle, 200).find("hubSaveFailed") != std::string::npos);  // a settlement whose autosave failed is not counted
    const auto start = body.find("startCareerCompany( bootCareer");
    REQUIRE(start != std::string::npos);
    const auto kept = body.find("career.active()");
    REQUIRE(kept != std::string::npos);
    CHECK(kept < start);                                                          // the check of a loaded company comes first
    CHECK(body.substr(kept, start - kept).find("else") != std::string::npos);    // and the start is its else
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

TEST_CASE("Career r4 (astra MED): the hub save has a destination after a load, and a failed save is told to the player") {
    const std::string adapter = readSource("/code/logisticsdata_career.cpp");
    CHECK(adapter.find("if ( career.active() && career.saveName.empty() ) career.saveName = newSaveName( career.company );") != std::string::npos);   // an older save
    CHECK(adapter.find("IDS_AUTOSAVE_NAME") == std::string::npos);                   // never the name of a normal campaign's autosave
    const std::string results = readSource("/code/missionresults.cpp");
    const auto writer = results.find("void MissionResults::end()");
    REQUIRE(writer != std::string::npos);
    CHECK(results.find("career.active()", writer) < results.find("IDS_AUTOSAVE_NAME", writer));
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


TEST_CASE("Career r6: every adapter hub transaction saves itself; the window only reports a failed save") {
    const std::string adapter = readSource("/code/logisticsdata_career.cpp");
    std::size_t saves = 0;
    for (auto at = adapter.find("saveHubTransaction();"); at != std::string::npos; at = adapter.find("saveHubTransaction();", at + 1)) ++saves;
    CHECK(saves == 9);                                                          // start, accept, cancel, debrief, settle, hire, two sales, jump
    const std::string hub = body(readSource("/code/career_preview.h"), "inline Action previewPrimary(");
    CHECK(hub.find("data.hubSaveFailed") != std::string::npos);
    CHECK(hub.find("autosaveCareerHub") == std::string::npos);                  // the window never saves on its own: the real flows are the scenario rows
}

TEST_CASE("Career hub (astra r8 HIGH): both load paths build and open the dialog; the window is never open without an instance") {
    const std::string menu = readSource("/code/mainmenu.cpp");
    const std::string campaign = readSource("/code/mainmenu_campaign.cpp");
    const auto fn = campaign.find("bool MainMenu::openCareerHub()");
    REQUIRE(fn != std::string::npos);
    const std::string open = campaign.substr(fn, campaign.find("// New Campaign", fn) - fn);
    CHECK(open.find("CareerDialog::init()") != std::string::npos);
    CHECK(open.find("CareerDialog::instance()->begin()") != std::string::npos);
    CHECK(open.find("previewOpen") == std::string::npos);   // only begin() opens it, after init succeeded
    CHECK(open.find("introOver = true;") != std::string::npos);   // the splash ends first: update() returns early and render() skips the dialog while it runs
    CHECK(open.find("introOver = true;") < open.find("CareerDialog::instance()->begin()"));
    std::size_t at = 0, sites = 0;
    while ((at = menu.find("mc2::career::loadReachesHub() && openCareerHub()", at)) != std::string::npos) { ++sites; ++at; }
    CHECK(sites == 2);                                       // the boot-load hook and the load dialog
    CHECK(menu.find("mc2::career::previewOpen = true;") == std::string::npos);
    CHECK(campaign.find("mc2::career::previewOpen = true;") == std::string::npos);   // no other way to open it without the dialog
}

TEST_CASE("Campaign switch (1574 MED 5): pack A's weapons never reach pack B's shop") {
    // switchModLayers takes back the weapon table and the ADD rows before the catalog reload, which fills them only when empty.
    const std::string sw = body(readSource("/code/mainmenu_campaign.cpp"), "bool switchModLayers(");
    const auto reload = sw.find("LogisticsData::instance->reloadForModLayers();");
    REQUIRE(reload != std::string::npos);
    CHECK(sw.find("MasterComponent::freeMasterList();") < reload);
    CHECK(sw.find("equipmentRestoreAddFill({});") < reload);
    // The splash's initFast no longer builds the catalog early under equipment_add, like prepareMechBayData.
    const std::string fast = body(readSource("/code/logisticsdata_init.cpp"), "void LogisticsData::initFast()");
    const std::string fastBody = fast.substr(0, fast.find("\n}"));
    CHECK(fastBody.find("if ( !equipmentAddPublishes() ) startPhaseB();") != std::string::npos);
}

TEST_CASE("Career hub (astra r8 HIGH): the dialog runs board entry before the offers, and wires CANCEL and ORDER to the adapter") {
    const std::string dialog = readSource("/code/career_dialog.cpp");
    const auto refresh = dialog.find("void CareerDialog::refresh()");
    REQUIRE(refresh != std::string::npos);
    const auto enter = dialog.find("previewEnter()", refresh);
    const auto lines = dialog.find("page().lines()", refresh);
    REQUIRE(enter != std::string::npos);
    CHECK(enter < lines);
    CHECK(dialog.find("page().pressCancel()") != std::string::npos);
    CHECK(dialog.find("page().pressOrder()") != std::string::npos);
    const std::string pages = readSource("/code/career_pages.h");
    CHECK(pages.find("previewCancelPress") != std::string::npos);
    CHECK(pages.find("previewOrderPress") != std::string::npos);
    const std::string page = readSource("/data/defs/ui/packages/default/game/mcl_career.fit");
    CHECK(page.find("game.mcl_career.button.cancel") != std::string::npos);
    CHECK(page.find("legacyId = 91") != std::string::npos);
    CHECK(page.find("game.mcl_career.button.order") != std::string::npos);
    CHECK(page.find("legacyId = 92") != std::string::npos);
}
