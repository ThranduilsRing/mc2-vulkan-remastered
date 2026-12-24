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
State company(Order order = Order::allMaps, long cbills = 80000) { State s; REQUIRE(s.start("Home Company", cbills, order)); return s; }
std::vector<CareerMap> maps(int n, long pay = 0) {
    std::vector<CareerMap> out;
    for (int i = 0; i < n; ++i) out.push_back({"map_" + std::to_string(i), "Map " + std::to_string(i), 200, pay});
    return out;
}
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

TEST_CASE("Career home: the payload still holds the career's own campaign file") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/scripts/deploy_payload.py", std::ios::binary);
    REQUIRE(in.good());
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    CHECK(text.find("\"data/campaign/mc2career.fit\"") != std::string::npos);   // without it validateCampaignSave refuses the company's save
}
