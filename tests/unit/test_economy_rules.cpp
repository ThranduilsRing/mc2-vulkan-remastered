// Trigger: code/economy_rules.h (C-Bill payout multiplier, salvage price factor).
#include "doctest.h"

#include "economy_rules.h"
#include "error_code.h"

#include <climits>

using namespace mc2::rules;

TEST_CASE("economy rules: defaults equal today's behaviour exactly") {
    GameRules g;
    CHECK(payoutScaled(1234, g.cbillMultiplier) == 1234);
    CHECK(payoutScaled(0, g.cbillMultiplier) == 0);
    CHECK(payoutScaled(-7, g.cbillMultiplier) == -7);
    CHECK(payoutScaled(INT_MAX, g.cbillMultiplier) == INT_MAX);
    CHECK(salvagePriceFactor(g.salvage) == .8f);
    CHECK(salvagePriceFactor(kSalvageMC2) == .8f);
}

TEST_CASE("economy rules: payout scales the right way, truncating toward zero") {
    CHECK(payoutScaled(1000, 150) == 1500);
    CHECK(payoutScaled(1000, 50) == 500);
    CHECK(payoutScaled(1000, 200) == 2000);
    CHECK(payoutScaled(999, 50) == 499);
    CHECK(payoutScaled(-999, 50) == -499);
    CHECK(payoutScaled(1, 99) == 0);
}

TEST_CASE("economy rules: payout clamps to int") {
    CHECK(payoutScaled(INT_MAX, 200) == INT_MAX);
    CHECK(payoutScaled(INT_MIN, 200) == INT_MIN);
    CHECK(payoutScaled(INT_MAX, 150) == INT_MAX);
}

TEST_CASE("economy rules: salvage factor per mode") {
    CHECK(salvagePriceFactor(kSalvageGenerous) == 0.6f);
    CHECK(salvagePriceFactor(kSalvageScarce) == 1.0f);
    CHECK(salvagePriceFactor(kSalvageGenerous) < salvagePriceFactor(kSalvageMC2));
    CHECK(salvagePriceFactor(kSalvageScarce) > salvagePriceFactor(kSalvageMC2));
    CHECK(salvagePriceFactor(99) == .8f);
}

TEST_CASE("economy rules: limited supply consumes purchases and retains stripped weapons") {
    WeaponSupply supply;
    CHECK(weaponSupplyCap(0) == 0);
    CHECK(weaponSupplyCap(1) == 2);
    CHECK(weaponSupplyCap(2) == 1);
    CHECK(weaponSupplyCap(3) == 3);
    CHECK(supply.allows(0, {{7, 99}}));
    CHECK(supply.allows(2, {{7, 2}}));
    CHECK_FALSE(supply.allows(2, {{7, 3}}));
    supply.settle({{7, 2}});
    CHECK_FALSE(supply.allows(2, {{7, 1}}));
    CHECK(supply.allows(2, {{8, 2}}));
    supply.settle({{7, -3}}); // salvage or an existing loadout stripped in the lab
    CHECK(supply.spare[7] == 3);
    CHECK(supply.allows(2, {{7, 3}}));
    supply.settle({{7, 3}});
    CHECK(supply.spare[7] == 0);
    CHECK(supply.bought[7] == 2);
    CHECK(supply.allows(1, {{7, 0}}));
    CHECK(supply.allows(1, {{7, -1}})); // lowering the cap must still allow stripping
    supply.bought.clear();
    CHECK(supply.allows(2, {{7, 2}}));
}

TEST_CASE("economy rules: only a ticked salvage row is received; a vehicle never enters the mech bay as a mech") {
    CHECK(salvageRowReceipt(true, false, false) == SalvageReceipt::Inventory);    // a ticked mech joins the mech bay
    CHECK(salvageRowReceipt(true, true, true) == SalvageReceipt::Inventory);      // PurchaseVehicles ON: a deployable vehicle
    CHECK(salvageRowReceipt(true, true, false) == SalvageReceipt::Stockpile);     // PurchaseVehicles OFF: the stockpile
    CHECK(salvageRowReceipt(false, false, true) == SalvageReceipt::None);         // not ticked: not kept, under any rule
    CHECK(salvageRowReceipt(false, true, true) == SalvageReceipt::None);
    CHECK(salvageRowReceipt(false, true, false) == SalvageReceipt::None);
    CHECK(salvagedVehicleDeployable(true));
    CHECK_FALSE(salvagedVehicleDeployable(false));
}

TEST_CASE("economy rules: a vehicle bound for the stockpile costs nothing; a deployable one costs its shown price") {
    CHECK(salvageRowPrice(true, true, 2816) == 2816);
    CHECK(salvageRowPrice(true, false, 2816) == 0);
    CHECK(salvageRowPrice(false, false, 2816) == 2816);   // a mech row always costs its price
}

TEST_CASE("economy rules: foot infantry by its data, never by name") {
    struct Unit { const char* name; float tons; bool vehicle, sensorContact, pathLocks, foot; };
    // Values read from the unit data (E:/mc2-live/proofs/957-salvage-rows/unit_table.txt: mc2x-compat object2.pak #241 infantry,
    // #242 PoweredArmor; compat-core #1372 icerunner). No shipped mech chassis is 5 t or lighter: the Elemental row is the rule's mech arm.
    constexpr Unit units[] = {
        {"stock Infantry", 1, true, false, false, true},
        {"stock PoweredArmor", 5, true, false, false, true},
        {"MC2X Infantry", 1, true, true, false, true},
        {"MC2X PoweredArmor", 2, true, true, false, true},
        {"an Elemental on a mech chassis", 5, false, true, true, true},
        {"Carver Gnome", 5, true, false, false, true},
        {"mw5_infantry_gunner", 1, true, false, false, true},
        {"mw5_clan_elemental", 5, true, false, false, true},
        {"stock Jeep", 5, true, true, false, false},
        {"stock ArmoredCar", 5, true, true, false, false},
        {"stock Forklift", 5, true, true, false, false},
        {"stock Motorcycle", 1, true, true, true, false},
        {"MC2X forklift (#243: its \"//b PathLocks = FALSE\" is a comment FitIniFile never reads)", 2, true, true, true, false},
        {"compat-core IceRunner", 70, true, false, true, false},
        {"stock LRM Carrier", 50, true, true, true, false},
        {"stock Centipede", 15, true, true, true, false},
        {"scoutcopter", 5, true, true, true, false},
        {"mw5 igor_lifter", 5, true, true, true, false},
        {"a 20 t mech", 20, false, true, true, false},
    };
    for (const auto& u : units) {
        CAPTURE(u.name);
        CHECK(footInfantry(u.tons, u.vehicle, u.sensorContact, u.pathLocks) == u.foot);
    }
}

TEST_CASE("economy rules: foot infantry stays where the campaign sells it, and is hidden elsewhere") {
    CHECK(footHidden(true, false));
    CHECK_FALSE(footHidden(true, true));
    CHECK_FALSE(footHidden(false, false));
}

TEST_CASE("economy rules: one answer for the salvage count and its vehicle rows") {
    CHECK(salvageVehicleRow(true, true, false));          // LRM Carrier, Centipede
    CHECK_FALSE(salvageVehicleRow(true, true, true));     // infantry
    CHECK_FALSE(salvageVehicleRow(true, false, false));   // a wreck with no catalog variant
    CHECK_FALSE(salvageVehicleRow(false, true, false));
    // 8 infantry and a variant-less wreck open no screen; one LRM Carrier more opens it.
    long rows = 0;
    for (int i = 0; i < 8; ++i) rows += salvageVehicleRow(true, true, true);
    rows += salvageVehicleRow(true, false, false);
    CHECK(rows == 0);
    CHECK_FALSE(showSalvageScreen(false, rows));
    rows += salvageVehicleRow(true, true, false);
    CHECK(rows == 1);
    CHECK(showSalvageScreen(false, rows));
}

TEST_CASE("economy rules: the salvage panel prints whole tons") {
    CHECK(tonsText(15.f) == "15");
    CHECK(tonsText(1.f) == "1");
    CHECK(tonsText(32.5f) == "33");
    CHECK(tonsText(0.f) == "0");
}

TEST_CASE("economy rules: the vehicle stockpile counts by name and ignores empty or non-positive adds") {
    VehicleStockpile s;
    s.add("Bulldog"); s.add("Bulldog"); s.add("Infantry", 3); s.add("", 5); s.add("Zero", 0);
    CHECK(s.total() == 5);
    CHECK(s.held.at("Bulldog") == 2);
    CHECK(s.held.size() == 2);
}

TEST_CASE("economy rules: vehicle salvage requires both toggles enemy ground and wreck") {
    CHECK(salvageVehicleEligible(true, true, true, false, true, false));
    CHECK(salvageVehicleEligible(true, true, true, false, false, true));
    CHECK_FALSE(salvageVehicleEligible(false, true, true, false, true, true));
    CHECK_FALSE(salvageVehicleEligible(true, false, true, false, true, true));
    CHECK_FALSE(salvageVehicleEligible(true, true, false, false, true, true));
    CHECK_FALSE(salvageVehicleEligible(true, true, true, true, true, true));
    CHECK_FALSE(salvageVehicleEligible(true, true, true, false, false, false));
}

TEST_CASE("economy rules: the salvage screen opens when the campaign says so or an eligible vehicle was wrecked") {
    CHECK(showSalvageScreen(true, 0));
    CHECK(showSalvageScreen(true, 5));
    CHECK(showSalvageScreen(false, 23));
    CHECK_FALSE(showSalvageScreen(false, 0));
}

TEST_CASE("economy rules: a pre-stockpile save moves its inventory vehicles to the stockpile, once") {
    CHECK(migrateVehicleToStockpile(false, true, false, false));
    CHECK_FALSE(migrateVehicleToStockpile(true, true, false, false));    // the save already has the stockpile block
    CHECK_FALSE(migrateVehicleToStockpile(false, false, false, false));  // a mech stays in the bay
    CHECK_FALSE(migrateVehicleToStockpile(false, true, true, false));    // a deployed (force group) vehicle stays
    CHECK_FALSE(migrateVehicleToStockpile(false, true, false, true));    // bought vehicles are legitimate inventory
}

TEST_CASE("economy rules: ticking a salvage row debits its price and unticking refunds it, except under infinite money") {
    CHECK(salvageRowBalanceDelta(false, true, 500) == -500);   // ticked on: debit
    CHECK(salvageRowBalanceDelta(false, false, 500) == 500);   // ticked off: refund
    CHECK(salvageRowBalanceDelta(false, true, 500) + salvageRowBalanceDelta(false, false, 500) == 0);   // tick and untick: same balance
    CHECK(salvageRowBalanceDelta(true, true, 500) == 0);       // infinite money: no row moves C-Bills
    CHECK(salvageRowBalanceDelta(true, false, 500) == 0);
}

TEST_CASE("economy rules: a salvage row counts only when the list accepted it") {
    constexpr long kTooMany = errorCode(0xEEEE0001u);   // TOO_MANY_ITEMS (gui/alistbox.h)
    CHECK(salvageRowInserted(0));
    CHECK(salvageRowInserted(127));          // the 128th row (index 127) is the last that fits
    CHECK_FALSE(salvageRowInserted(kTooMany));
    CHECK_FALSE(salvageRowInserted(-1));
}

TEST_CASE("economy rules: a salvage row is built only while the list has room") {
    CHECK(salvageRowHasRoom(0, 128));
    CHECK(salvageRowHasRoom(127, 128));
    CHECK_FALSE(salvageRowHasRoom(128, 128));
}
