// Trigger: code/campaign_economy.h (MCO/MC2X economy: RP exchange, fees, hiring, briefing tabs).
#include "doctest.h"

#include "campaign_economy.h"

using namespace mc2::economy;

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

TEST_CASE("campaign economy: RP exchange ledger cannot mint C-Bills across abort/loss/retry") {
    std::int64_t campaign = 5000, rp = 4000;
    for (int attempt = 0; attempt < 3; ++attempt) {   // abort/loss/retry: the mission restores its RP, the ledger is discarded
        RpLedger l;
        CHECK(l.sell(rp) == 4000);
        CHECK(l.effective(campaign) == 9000);
        l.discard();
        CHECK(campaign == 5000);
    }
    RpLedger l;                                       // buy then lose: nothing was charged
    std::int64_t bought = 0;
    CHECK(l.buy(campaign, bought) == 4 * bought);
    CHECK(l.pending == -4 * bought);
    l.discard();
    CHECK(campaign == 5000);
    RpLedger w;                                       // win: lands exactly once
    w.sell(rp);
    campaign += w.commit();
    CHECK(campaign == 9000);
    campaign += w.commit();
    CHECK(campaign == 9000);
}
