// Trigger: code/campaign_economy.h (MCO/MC2X economy: RP exchange, fees, hiring, briefing tabs).
#include "doctest.h"

#include "campaign_economy.h"
#include "preview_choice.h"
#include "inifile.h"

#include <climits>
#include <cstdio>
#include <map>
#include <ostream>
#include <string>

using namespace mc2::economy;

TEST_CASE("logistics pilot names prefer localized resources, then authored names") {
    CHECK(pilotDisplayName("Bubba", "Other", "CALLSIGN", "pmwbubba") == "Bubba");
    CHECK(pilotDisplayName("", "Bubba", "BUBBA", "pmwbubba") == "Bubba");
    CHECK(pilotDisplayName("", "", "BUBBA", "pmwbubba") == "BUBBA");
    CHECK(pilotDisplayName("  ", "", "", "pmwbubba") == "pmwbubba");
}

TEST_CASE("briefing preview fit preserves the requested size and caps both axes") {
    CHECK(briefingPreviewFitScale(160, 70, 200, 100) == 1.0f);
    CHECK(briefingPreviewFitScale(400, 70, 200, 100) == doctest::Approx(0.47f));
    CHECK(briefingPreviewFitScale(80, 400, 200, 100) == doctest::Approx(0.235f));
}

TEST_CASE("campaign economy: only campaigns that declare it get a profile") {
    CHECK(profileFor("", {}) == Profile{});
    CHECK(profileFor("", {"mco-compat"}) == Profile{});                       // stock campaign + MCO mechs add-on: unchanged
    CHECK(profileFor("exodus-dca4afc8", {"mco-compat"}) == Profile{true, true, true});
    CHECK(profileFor("MCO-Carver5", {}) == Profile{true, true, true});
    CHECK(profileFor("MC2X-DEE", {}) == Profile{true, false, false});
    CHECK(profileFor("some-campaign", {"mc2x-compat"}) == Profile{true, false, false});
    CHECK(profileFor("the-liberation-of-volstand-7be2f268", {}) == Profile{});
    CHECK(!profileFor("keid-v", {}).any());
}

TEST_CASE("campaign economy: imported campaigns with hashed ids get the rule from their declared compat base") {
    // An import's id carries a content hash, so nothing in the name names the rules: only the manifest dependency does.
    const Profile mco = profileFor("mercenary-s-star-6666df88", {"mco-compat"});
    CHECK(mco == Profile{true, true, true});
    CHECK(profileFor("mercenary-s-star-6666df88", {}) == Profile{});                // the same files without the declaration: no rule
    CHECK(profileFor("day-of-heroes-f867a61a", {"mco-compat"}) == Profile{true, true, true});
    const Profile mc2x = profileFor("day-of-heroes-f867a61a", {"mc2x-compat"});
    CHECK(mc2x == Profile{true, false, false});
    // The conversion, and the results line that shows it, are the same figure as the settlement pays.
    CHECK(rpPayout(mco, 50000) == 50000);                                           // no campaign declares a rate: 1:1
    CHECK(rpPayout(mc2x, 50000) == 50000);
    CHECK(rpPayout(profileFor("mercenary-s-star-6666df88", {}), 50000) == 0);
    CHECK(rpPayout(mco, 0) == 0);
    CHECK(rpResultsLabel(50000) + " " + rpResultsAmount(rpPayout(mco, 50000)) == "RESOURCE POINTS: 50000 -> +50000");
    const auto s = settleMission(mco, 72000, 50000, 12000, 800);
    CHECK(s.rpConverted == 50000);
    CHECK(s.rpCbills == rpPayout(mco, 50000));
    CHECK(s.balance == 72000 + 50000 - 12800);                                      // the RP lands, then the fees are paid
    CHECK(settleMission(mc2x, 300000, 50000, 12000, 800).balance == 350000);        // MC2X: the RP, no fees
}

TEST_CASE("campaign economy: RP to C-Bills is 1:1 and buying RP carries the penalty") {
    CHECK(cbillsForRp(0) == 0);
    CHECK(cbillsForRp(1234) == 1234);
    CHECK(cbillsForRp(-5) == 0);
    CHECK(rpForCbills(10000) == 2500);
    CHECK(rpForCbills(10003) == 2500);   // whole RP only
    CHECK(rpForCbills(3) == 0);
    CHECK(costOfRp(2500) == 10000);
    CHECK(costOfRp(rpForCbills(10003)) == 10000);   // the remainder is not charged
    // a round trip loses three quarters: the penalty
    CHECK(cbillsForRp(rpForCbills(10000)) == 2500);
}

TEST_CASE("campaign economy: a buy press spends one chunk, or everything when poorer") {
    std::int64_t rp = -1;
    CHECK(buyChunk(50000, rp) == 10000);
    CHECK(rp == 2500);
    CHECK(buyChunk(10000, rp) == 10000);
    CHECK(rp == 2500);
    CHECK(buyChunk(7001, rp) == 7000);      // 1750 RP; one C-Bill left over
    CHECK(rp == 1750);
    CHECK(buyChunk(3, rp) == 0);
    CHECK(rp == 0);
    CHECK(buyChunk(-100, rp) == 0);
    CHECK(rp == 0);
}

TEST_CASE("campaign economy: fee rounding") {
    CHECK(mechMaintenance(0) == 0);
    CHECK(mechMaintenance(-10) == 0);
    CHECK(mechMaintenance(149) == 1);
    CHECK(mechMaintenance(150) == 2);
    CHECK(mechMaintenance(2000000) == 20000);
    CHECK(pilotSalary(0, 0) == 0);
    CHECK(pilotSalary(60, 70) == 2600);
    CHECK(pilotSalary(-5, 10) == 200);
    CHECK(pilotSalary(0.025f, 0) == 1);     // 0.5 rounds up
    CHECK(hireCost(2600) == 26000);
    CHECK(hireCost(0) == 0);
}

TEST_CASE("campaign economy: mission settlement") {
    const Profile mco{true, true, true}, mc2x{true, false, false}, stock{};
    auto s = settleMission(mco, 100000, 4000, 2600, 800);
    CHECK(s.rpConverted == 4000);
    CHECK(s.balance == 100000 + 4000 - 3400);
    CHECK(s.unpaid == 0);
    s = settleMission(mc2x, 100000, 4000, 2600, 800);      // MC2X: conversion only, no fees
    CHECK(s.balance == 104000);
    CHECK(s.salaries == 0);
    s = settleMission(stock, 100000, 4000, 2600, 800);     // stock: nothing happens
    CHECK(s.balance == 100000);
    CHECK(s.rpConverted == 0);
    s = settleMission(mco, 1000, 0, 2600, 800);            // cannot pay: the player starts at zero, the shortfall is reported
    CHECK(s.balance == 0);
    CHECK(s.unpaid == 2400);
}

TEST_CASE("campaign economy: briefing tabs from the MCO blurbs") {
    const auto none = briefingTabs("", "", "");
    CHECK(!none.any());
    const auto stock = briefingTabs("  \r\n ", "   ", "");   // blank-padded blurbs are not text
    CHECK(!stock.any());
    const auto t = briefingTabs("14 days later\r\nThings are quiet. ", ">Planet: Ambrosia.\r\n>Terrain: Volcanic Rock.      ", "You are Brent St. John.  \r\n\r\n ");
    CHECK(t.hasStory());
    CHECK(t.hasTactical());
    CHECK(t.story == "14 days later\nThings are quiet.\n\nYou are Brent St. John.");
    CHECK(t.tactical == ">Planet: Ambrosia.\n>Terrain: Volcanic Rock.");
    const auto only5 = briefingTabs("", "", "Background only");
    CHECK(only5.story == "Background only");
    CHECK(!only5.hasTactical());
    const auto only4 = briefingTabs("", "Tactical only", "");
    CHECK(!only4.hasStory());
    CHECK(only4.hasTactical());
}

// A stand-in for the FitIniFile the in-mission save writes the ledger to (the ledger is templated on the file type).
struct FakeSaveFile {
    std::map<std::string, long> v;
    void writeIdLong(const char* k, long x) { v[k] = x; }
    long readIdLong(const char* k, long& x) { auto it = v.find(k); if (it == v.end()) return 1; x = it->second; return 0; }
};

TEST_CASE("campaign economy: RP exchange ledger cannot mint or lose C-Bills across abort/loss/retry or save/load") {
    const std::int64_t rp = 4000;
    // Abort/loss/retry: the mission restores its RP and the ledger is discarded, so the campaign balance never moves.
    RpLedger l;
    CHECK(l.sell(rp) == 4000);
    CHECK(l.effective(5000) == 9000);
    l.discard();
    CHECK(l.effective(5000) == 5000);
    std::int64_t bought = 0;
    CHECK(l.buy(5000, bought) == 4 * bought);
    CHECK(l.pending == -4 * bought);
    l.discard();
    CHECK(l.commit() == 0);
    // Win: lands exactly once.
    RpLedger w;
    w.sell(rp);
    CHECK(w.commit() == 4000);
    CHECK(w.commit() == 0);

    // Sell, save, quit, load in a new process: the sale is still pending and lands on the win (it was lost before).
    RpLedger sold; FakeSaveFile file;
    sold.sell(rp); sold.save(file);
    RpLedger afterLoad; afterLoad.load(file);
    CHECK(afterLoad.pending == 4000);
    CHECK(afterLoad.commit() == 4000);

    // Buy, save, quit, load: the charge for the bought RP survives, so the RP is not free (it was before).
    RpLedger bou; FakeSaveFile file2;
    bou.buy(5000, bought); bou.save(file2);
    RpLedger afterLoad2; afterLoad2.load(file2);
    CHECK(afterLoad2.pending == -4 * bought);

    // Quick load in the same process: the load REPLACES the pending value, so quick-save, sell, quick-load, repeat mints nothing.
    RpLedger live; FakeSaveFile quick;
    live.save(quick);                                  // quick save with nothing pending: nothing is written
    CHECK(quick.v.empty());
    for (int i = 0; i < 3; ++i) { live.sell(rp); live.load(quick); }
    CHECK(live.commit() == 0);

    // A save from before the ledger existed has no key: pending 0.
    RpLedger old; old.pending = 123; FakeSaveFile none;
    old.load(none);
    CHECK(old.pending == 0);
}


TEST_CASE("campaign economy: script money pays once on a win, survives an in-mission save, bad keys load as 0") {
    ScriptMoney m; m.add(300); m.add(-1000); CHECK(m.held == 0); m.add(300); m.add(LONG_MAX);
    CHECK(m.held == ScriptMoney::Max);
    m.held = 300; FakeSaveFile f; m.save(f);
    ScriptMoney back; back.held = 9; back.load(f); CHECK(back.held == 300);
    CHECK(back.take() == 300); CHECK(back.take() == 0);
    FakeSaveFile none, bad; bad.v["ScriptMoney"] = -5; back.held = 9; back.load(none); CHECK(back.held == 0); back.held = 9; back.load(bad); CHECK(back.held == 0);
}

TEST_CASE("campaign economy: RP ledger keeps every signed 64-bit pending value through a real FIT file") {
    RpLedger overflow;
    overflow.sell(2147483647); overflow.sell(1);              // a credit past 32 bits, reached through the mutators
    for (const std::int64_t v : {std::int64_t{0}, std::int64_t{2147483647}, overflow.pending, std::int64_t{-2147483648LL},
                                 std::int64_t{-2147483649LL}, std::int64_t{1} << 40, -(std::int64_t{1} << 40)}) {
        CAPTURE(v);
        const std::string path = "economy_ledger_scratch.fit";
        std::remove(path.c_str());
        {
            FitIniFile f; REQUIRE(f.create(path.c_str()) == NO_ERR);
            f.writeBlock("General");
            RpLedger l; l.pending = v; l.save(f);
            f.close();
        }
        RpLedger back; back.pending = 77;
        {
            FitIniFile f; REQUIRE(f.open(path.c_str()) == NO_ERR);
            REQUIRE(f.seekBlock("General") == 0);
            back.load(f);
            f.close();
        }
        std::remove(path.c_str());
        CHECK(back.pending == v);
        CHECK(back.commit() == v);
        CHECK(back.commit() == 0);
    }
}
