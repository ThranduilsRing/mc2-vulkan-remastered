// Trigger: item 1060, the career without a mod. code/career_content.h (Ground), code/career_home.h (the company's files and home campaign),
// code/career_catalog.h (the maps of the base game) and the state rules they need. Engine-free; the last case pins the engine side by source.
#include "doctest.h"
#include "career_catalog.h"
#include "career_home.h"
#include "career_trip.h"
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

using namespace mc2::career;

namespace {
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
MissionFacts file(const char* mission, const char* fitOwner = "", const char* pakOwner = "") { return {mission, 0x1111, 0x2222, fitOwner, pakOwner}; }
std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}
const std::string map = "[Terrain]\nl X = 1\n[MissionSettings]\nst MissionName = \"First Light\"\nst Blurb2 = \"Go.\"\nf DropWeightLimit = 180.0\nb IsSinglePlayer = FALSE\n"
    "[Part1]\nb PlayerPart = TRUE\nl TeamID = 0\n[Part2]\nb PlayerPart = FALSE\nl TeamID = 1\n"
    "[Team0Objectives]\nl NumObjectives = 2\n[Team0Objective0]\nl Priority = 1\nl NumConditions = 1\nl ResourcePoints = 4000\n"
    "[Team0Objective1]\nl Priority = 2\nl NumConditions = 1\nl ResourcePoints = 1500\n";
std::string verdict(const std::string& text, bool pak = true, const char* mission = "mc2_m09") { return mapRefusal(mission, mapFacts(text), pak); }
State company(Order order = Order::allMaps, long cbills = 80000) { State s; REQUIRE(s.start("Home Company", cbills, order)); return s; }
std::vector<CareerMap> maps(int n, long pay = 0) {
    std::vector<CareerMap> out;
    for (int i = 0; i < n; ++i) out.push_back({"map_" + std::to_string(i), "Map " + std::to_string(i), 200, pay});
    return out;
}
}

TEST_CASE("Career home: the stock files qualify with no mod, on the stock campaign and on the career's own") {
    for (const auto campaign : {stockCampaign, homeCampaign}) {
        const Ground ground{"", std::string(campaign)};
        const auto q = qualify(ground, "", file("mc2_01"), knownBadMissions);
        CHECK(q.reason.empty());
        CHECK(q.source.approved);
        CHECK(q.source.mod.empty());
        CHECK_FALSE(qualify(ground, "some-mod", file("mc2_01"), knownBadMissions).source.approved);                   // a mod over the base game
        CHECK_FALSE(qualify(ground, "", file("mc2_01", "rules-mod", "rules-mod"), knownBadMissions).source.approved); // served by another mod
    }
    // A mod's campaign may use a map of the base game, but only when both files are the base game's.
    CHECK(qualify({"some-mod", "main"}, "some-mod", file("mc2_01"), knownBadMissions).source.approved);
    CHECK_FALSE(qualify({"some-mod", "main"}, "some-mod", file("mc2_01", "some-mod", ""), knownBadMissions).source.approved);
}

TEST_CASE("Career home: the Carver V fingerprint stays what older saves hold") {
    const MissionFacts facts{"acb_carver_01", 0x1111, 0x2222, std::string(carverMod), std::string(carverMod)};
    const Ground ground{std::string(carverMod), std::string(carverCampaign)};
    CHECK(qualify(ground, carverMod, facts, knownBadMissions).source.fingerprint == fingerprint(carverMod, carverCampaign, facts));
}

TEST_CASE("Career home: the ground of a new company") {
    using List = std::vector<ModCampaign>;
    const List none, one{{"main", 3}}, driftwood{{"campaign", 1}, {"main_campaign", 11}, {"tutorial", 5}};   // a test campaign beside the real one
    const Ground real{"some-mod", "main_campaign"};
    CHECK(groundFor(Order::allMaps, "some-mod", driftwood).value() == Ground{"", "mc2career"});
    CHECK(groundFor(Order::campaign, "", none).value() == Ground{"", "campaign"});
    CHECK(groundFor(Order::campaign, "", none, "tutorial").value() == Ground{"", "campaign"});   // Training Sims are no career
    CHECK(groundFor(Order::campaign, "some-mod", one).value() == Ground{"some-mod", "main"});
    CHECK(groundFor(Order::campaign, "some-mod", driftwood).value() == real);
    CHECK(groundFor(Order::random, "some-mod", driftwood).value() == real);
    CHECK(groundFor(Order::campaign, "some-mod", driftwood, "campaign").value() == Ground{"some-mod", "campaign"});   // the one the player started
    CHECK(groundFor(Order::campaign, "some-mod", driftwood, "tutorial").value() == real);
    CHECK(groundFor(Order::campaign, "some-mod", driftwood, "of_another_mod").value() == real);
    CHECK(groundFor(Order::campaign, "some-mod", List{{"b", 4}, {"c", 4}}).value().campaign == "b");   // equal sizes: the first by name
    CHECK(groundFor(Order::campaign, "some-mod", List{{"broken", 0}, {"tutorial", 5}}).value().campaign == "tutorial");
    CHECK_FALSE(groundFor(Order::campaign, "some-mod", List{{"broken", 0}}));
    const auto nothing = groundFor(Order::campaign, "some-mod", none);
    REQUIRE_FALSE(nothing);
    CHECK(nothing.error().find("some-mod") != std::string::npos);
    CHECK(campaignStem("data\\campaign\\Carver5Redux.fit") == "carver5redux");
    CHECK(campaignStem("mc2career") == "mc2career");
}

TEST_CASE("Career home: every company gets a save name of its own, or none") {
    std::set<std::string> used;
    const auto taken = [&](const std::string& name) { return used.contains(name); };
    // No capitals: the save is written through a path helper that lower-cases, so a case-sensitive disk would never find another name taken.
    CHECK(freeSaveName("Ember Quay Company", taken) == "career_ember_quay_company");
    CHECK_FALSE(saveNameOk("career_Ember"));
    CHECK_FALSE(saveNameOk("Career_ember"));
    used.insert("career_ember_quay_company");
    CHECK(freeSaveName("Ember Quay Company", taken) == "career_ember_quay_company_2");
    CHECK(freeSaveName("..\\..\\evil", taken).find_first_of("./\\") == std::string::npos);
    CHECK(saveNameOk(freeSaveName(std::string(400, 'x'), taken)));
    CHECK(saveNameOk(freeSaveName("", taken)));
    CHECK(freeSaveName("Co", [](const std::string&) { return true; }).empty());   // nothing free: the caller must not overwrite one
    State s = company();
    CHECK(quickSaveName(State{}) == "testgame");
    CHECK(quickSaveName(s) == "testgame");
    s.saveName = "career_home_company";
    CHECK(quickSaveName(s) == "career_home_company");
}

TEST_CASE("Career home: a map is listed by what is in its file") {
    CHECK(verdict(map).empty());                                                     // like mc2_m09: the multiplayer flag does not decide
    const auto facts = mapFacts(map);
    CHECK(facts.title == "First Light");
    CHECK(facts.dropLimit == 180.0);
    CHECK(facts.objectivePay == 5500);
    CHECK(verdict(map, false) == "no pak file");
    CHECK(verdict(map, true, "tut_03") == "training");
    CHECK(verdict(map, true, "gaea_peaks_01") == "test map");
    CHECK(verdict(map, true, "mc2_m09.playtest-orig") == "editor copy");             // the editor's safety copy of a map is no second map
    CHECK(verdict("[Terrain]\nl X = 1\n") == "no mission settings");
    CHECK(verdict(replaced(map, "st Blurb2 = \"Go.\"\n", "")) == "no name or no briefing");
    CHECK(verdict(replaced(map, "st MissionName", "st OtherName")) == "no name or no briefing");
    CHECK(verdict(replaced(map, "PlayerPart = TRUE", "PlayerPart = FALSE")) == "no player start");
    CHECK(verdict(replaced(map, "Priority = 1", "Priority = 2")) == "no main objective");   // like mc2_m01
    CHECK(verdict(replaced(map, "NumConditions = 1", "NumConditions = 0")) == "no main objective");
    CHECK(verdict(replaced(map, "180.0", "0")) == "drop limit too low");
    CHECK(verdict(replaced(map, "f DropWeightLimit = 180.0\n", "")).empty());              // the game's default limit
}

TEST_CASE("Career home: the board is three maps the company can play, the same after a reload, and won maps come back last") {
    State s = company();
    const auto list = maps(8);
    const auto board = allMapsBoard(s, list, 30);
    REQUIRE(board.size() == 3);
    const auto again = allMapsBoard(s, list, 30);
    for (std::size_t i = 0; i < board.size(); ++i) {
        CHECK(board[i].source.mission == again[i].source.mission);
        CHECK(board[i].source.payout == again[i].source.payout);
        CHECK(board[i].source.payout >= minBonus + minMissionPay);   // the map pays nothing: the contract tops it up
        CHECK(board[i].source.title.starts_with("Map "));
    }
    CHECK(allMapsBoard(s, maps(8, 50000), 30).front().source.payout < minBonus + minMissionPay + bonusStep * bonusSteps);
    CHECK(allMapsBoard(s, list, 201).empty());                      // no map takes the lightest mech
    CHECK(allMapsBoard(s, maps(2), 30).size() == 2);
    s.completed = {"map_0", "map_1", "map_2", "map_3", "map_4"};
    for (const auto& c : allMapsBoard(s, list, 30)) CHECK_FALSE(hasWon(s, c.source.mission));
    s.completed.push_back("map_5");                                 // two left: every map is on offer again
    CHECK(allMapsBoard(s, list, 30).size() == 3);
}

TEST_CASE("Career home: equal names in two packs count apart in ALL MAPS; the campaign orders keep the bare name") {
    CHECK(completedKey(Order::allMaps, "pack-a", "m") != completedKey(Order::allMaps, "pack-b", "m"));
    CHECK(completedKey(Order::allMaps, "", "m") == "m");
    CHECK(completedKey(Order::campaign, "pack-a", "m") == "m");
}

TEST_CASE("Career home: a contract left before its end is ready again, and repairs never make debts") {
    State s = company(Order::allMaps, 100);
    CHECK_FALSE(s.recall());
    MissionSource source{"", "mc2_05", "cv1-1", "e", "o", 0, true, "Five", "mc2career"};
    REQUIRE(s.accept({s.nextId, source, 1}));
    CHECK(homeContractMap(s) == "mc2_05");
    CHECK(homeSaveLabel(s)->title == "Five");
    REQUIRE(s.launch(source));
    REQUIRE(s.recall());
    CHECK(s.phase == Phase::ready);
    REQUIRE(s.launch(source));
    CHECK_FALSE(homeSlot(s).won);
    State winner = s;
    REQUIRE(winner.finish(winner.contract->id, {true, 0}));
    CHECK(homeSlot(winner).won);                                   // the slot is completed only while the win of THIS map waits to be settled
    REQUIRE(winner.settle(winner.contract->id, 100));
    REQUIRE(winner.accept({winner.nextId, MissionSource{"", "mc2_08", "cv1-2", "e", "o", 0, true, "Eight", "mc2career"}, 1}));
    CHECK(homeSlot(winner).mission == "mc2_08");
    CHECK_FALSE(homeSlot(winner).won);
    REQUIRE(s.finish(s.contract->id, {false, 130000}));
    CHECK_FALSE(homeSlot(s).won);
    CHECK(s.settlementDelta(100) == -100);
    CHECK(s.settlementDelta(-50) == 0);
    REQUIRE(s.settle(s.contract->id, 0));
    CHECK(homeContractMap(s).empty());
    CHECK(homeSaveLabel(s)->title == "Between contracts");
    CHECK(homeSaveLabel(s)->mission.empty());
    State campaign = company(Order::campaign);
    CHECK_FALSE(homeSaveLabel(campaign));                          // every other save keeps the text it has today
    CHECK_FALSE(homeSaveLabel(State{}));
    CHECK(homeContractMap(campaign).empty());
}

TEST_CASE("Career home: every board holds a map of the base game; the packs fill the rest and pay by their own rule") {
    State s = company();
    const auto base = maps(8);
    auto all = base;
    for (int i = 0; i < 40; ++i) all.push_back({"map_" + std::to_string(i), "", 40, i % 2 ? 0 : 3000000, "pack"});   // packs share mission names
    long fromPacks = 0;
    for (long id = 1; id <= 20; ++id) {
        s.nextId = id;
        const auto board = allMapsBoard(s, all, 60);   // 60 t: the lightest own mech is no matter on a pack's 40 t map
        REQUIRE(board.size() == 3);
        CHECK(board.front().source.mod.empty());
        CHECK(board.front().source.mission == allMapsBoard(s, base, 60).front().source.mission);   // the same first offer before the packs are read
        for (const auto& c : board) {
            if (c.source.mod.empty()) continue;
            ++fromPacks;
            CHECK(c.source.objective == packObjective);
            CHECK(c.source.payout >= minBonus + minMissionPay);
            CHECK(c.source.payout <= maxPackPay + minBonus + bonusStep * (bonusSteps - 1));
        }
    }
    CHECK(fromPacks > 0);
    CHECK(allMapsBoard(s, all, 201).size() == 3);      // no base map takes the own mechs: the packs still give work
    for (const auto& c : allMapsBoard(s, all, 201)) CHECK(c.source.mod == "pack");
    for (int i = 0; i < 39; ++i) s.completed.push_back("pack/map_" + std::to_string(i));
    const auto late = allMapsBoard(s, all, 60);
    CHECK(late.size() == 3);                           // a pack's wins do not take the base maps of the same names away
}

TEST_CASE("Career home: a pack's copy of a map is listed once, the base game's first") {
    const std::vector<PackFile> files{{{"mc2_01", "One", 100, 0, "a"}, 11, ""}, {{"x", "X", 100, 0, "a"}, 12, ""}, {{"x_copy", "X", 100, 0, "b"}, 12, ""},
        {{"y", "Y", 100, 0, "b"}, 13, "no pak file"}};
    std::vector<std::string> reasons;
    const auto listed = listPackMaps(files, {{11, "mc2_01"}}, [&](const CareerMap& map, const std::string& why) { reasons.push_back(map.pack + "/" + map.mission + ": " + why); });
    CHECK(listed.ready);
    REQUIRE(listed.listed.size() == 1);
    CHECK(listed.listed.front().pack == "a");
    CHECK(listed.leftOut == 3);
    CHECK(reasons == std::vector<std::string>{"a/mc2_01: same map as mc2_01", "b/x_copy: same map as a/x", "b/y: no pak file"});
}

TEST_CASE("Career trip: the first end of the contract's own map counts, and it is booked once into the company that left") {
    State s = company();
    const MissionSource source{"pack", "x", "cv1-1", "e", "o", 60000, true, "X", "mc2career"};
    CHECK_FALSE(needsTrip(s));
    REQUIRE(s.accept({s.nextId, source, 1}));
    CHECK(needsTrip(s));
    CHECK(homeSlot(s).mission.empty());                // the pack's map never goes into the home campaign's slot
    std::optional<Trip> trip;
    CHECK_FALSE(noteEnd(trip, "pack", "x", true));     // a normal solo mission
    trip = Trip{"home.fit", s.contract->id, "pack", "x"};
    CHECK_FALSE(returnsNow(trip, true));               // nothing has ended: the title menu waits for BACK TO COMPANY
    CHECK_FALSE(bookOutcome(s, *trip));
    CHECK_FALSE(noteEnd(trip, "other", "x", true));
    CHECK_FALSE(noteEnd(trip, "pack", "y", true));
    CHECK(noteEnd(trip, "pack", "X", false));
    CHECK_FALSE(noteEnd(trip, "pack", "x", true));     // flown again and won: the first end stands
    CHECK(trip->won == false);
    CHECK(returnsNow(trip, true));
    CHECK_FALSE(returnsNow(trip, false));              // the menu over the mech bay
    trip->failed = true;
    CHECK_FALSE(returnsNow(trip, true));               // no second try by itself
    State other = s;
    REQUIRE(other.cancel());
    CHECK_FALSE(isHomeOf(*trip, other));
    CHECK_FALSE(bookOutcome(other, *trip));
    CHECK(other.phase == Phase::board);
    trip->won = true;
    REQUIRE(bookOutcome(s, *trip));
    CHECK(s.phase == Phase::debrief);
    CHECK_FALSE(homeSlot(s).won);
    CHECK(s.settlementDelta(80000) == 60000);
    CHECK_FALSE(bookOutcome(s, *trip));                // once
    REQUIRE(s.settle(s.contract->id, 140000));
    CHECK(s.completed == std::vector<std::string>{"pack/x"});
}

TEST_CASE("Career trip: the engine side, by source") {
    const std::string trip = readSource("/code/career_trip.cpp");
    const auto leave = trip.find("std::string leaveHome(");
    REQUIRE(leave != std::string::npos);
    CHECK(trip.find("data.autosaveCareerHub()", leave) < trip.find("homeFileHolds(trip)", leave));
    CHECK(trip.find("homeFileHolds(trip)", leave) < trip.find("data.career = {};", leave));
    CHECK(trip.find("data.career = {};", leave) < trip.find("host.mount(", leave));                       // no active company while the pack's catalogue is built
    CHECK(trip.find("data.setSingleMission(", leave) < trip.find("data.setRules(rules);", leave));       // the company's rules win over options.cfg
    // Whatever else the player starts or loads drops the trip, so a company never replaces it later.
    for (const char* rel : {"/code/logisticsdata.cpp", "/code/logisticsdata_save.cpp"}) CHECK(readSource(rel).find("careerTrip.reset();") != std::string::npos);
    const std::string end = readSource("/code/logistics.cpp");
    CHECK(end.find("careerTrip->won )") != std::string::npos);                                            // a lost map does not go back to its briefing
    CHECK(end.find("mc2::career::noteEnd(") < end.find("setMissionCompleted( );"));
    CHECK(readSource("/code/mechbayscreen_update.cpp").find("!LogisticsData::instance->careerTrip && GameRulesDialog::init()") != std::string::npos);
}

TEST_CASE("Career home: the engine side, by source") {
    // The contract's map goes in before the C-bills and the bought drop weight are read: otherwise that weight is refunded at each load.
    const std::string info = readSource("/code/logisticsmissioninfo.cpp");
    const auto load = info.find("LogisticsMissionInfo::load( FitIniFile& file");
    REQUIRE(load != std::string::npos);
    CHECK(info.find("setContractMission( home.mission )", load) < info.find("file.readIdLong( \"CBills\", CBills );", load));
    // The home campaign ships, and names two missions that open; the second one is hidden, so the campaign is neither solo nor ever over.
    const std::string home = readSource("/data/campaign/mc2career.fit");
    CHECK(home.find("l MissionCount = 2") != std::string::npos);
    CHECK(home.find("l NumberToComplete = 2") != std::string::npos);
    CHECK(home.find("b Hidden = TRUE") != std::string::npos);
    CHECK(readSource("/scripts/deploy_payload.py").find("\"data/campaign/mc2career.fit\"") != std::string::npos);
    // A mission the campaign still hides is neither offered nor launched.
    const std::string adapter = readSource("/code/logisticsdata_career.cpp");
    CHECK(adapter.find("missionInfo->isMissionOpen( names[i] )") != std::string::npos);
    CHECK(adapter.find("carverMod") == std::string::npos);          // no mod is asked for by name
    // recall() belongs to the opening of the window: refresh() also runs right after a LAUNCH and would undo it.
    const std::string dialog = readSource("/code/career_dialog.cpp");
    CHECK(dialog.find("career.recall()") < dialog.find("void CareerDialog::refresh()"));
    CHECK(dialog.find("career.recall()", dialog.find("void CareerDialog::refresh()")) == std::string::npos);
}
