// Trigger: component_rules.h and the mech/loadout/projectile component consumers.
#include "doctest.h"
#include "component_rules.h"
#include "compbas_changes.h"
#include "platform_str.h"
#include "missile_model_core.h"
#include <map>
#include <string>
#include <expected>

// Trigger: mechlabscreen.cpp and component_rules.h (same-grid drag completion).
TEST_CASE("components/drag cancellation restores origin and inventory drop removes") {
    using mc2::components::restoreGridDrag;
    CHECK(restoreGridDrag(true, false, false, false));
    CHECK_FALSE(restoreGridDrag(true, false, true, false));
    CHECK_FALSE(restoreGridDrag(true, true, false, false));
    CHECK(restoreGridDrag(true, true, false, true));
    CHECK(restoreGridDrag(true, false, true, true));
    CHECK_FALSE(restoreGridDrag(false, false, false, true));
}

TEST_CASE("components/omnimech rules hold only in the hardpoint lab with the switch on") {
    using namespace mc2::components;
    CHECK_FALSE(omniRulesApply(true, false, true));
    CHECK(omniRulesApply(true, true, true));
    CHECK_FALSE(omniRulesApply(true, true, false));
    CHECK_FALSE(omniRulesApply(false, true, true));
    CHECK_FALSE(omniRulesApply(false, false, true));
    // Weapon places: free in the classic lab, and in the hardpoint lab while the switch is on; never free for another 'Mech.
    CHECK(omniPlacesFree(true, false, false));
    CHECK(omniPlacesFree(true, true, true));
    CHECK_FALSE(omniPlacesFree(true, true, false));
    CHECK_FALSE(omniPlacesFree(false, true, true));
}

TEST_CASE("components/vanilla-only campaigns keep sensor, ECM and probe fixed") {
    using mc2::components::fixedElectronics;
    CHECK(fixedElectronics(true, true));
    CHECK_FALSE(fixedElectronics(true, false));
    CHECK_FALSE(fixedElectronics(false, true));
}

TEST_CASE("components/cooling refusal leaves required heat sink installed") {
    CHECK_FALSE(mc2::components::coolingAllowsRemoval(30, 10, 24));
    CHECK(mc2::components::coolingAllowsRemoval(30, 10, 20));
    CHECK(mc2::components::coolingAllowsRemoval(30, 10, 19));
}

TEST_CASE("components/grid move places once and rejected drop restores source") {
    for (bool reject : {false, true}) {
        long x = 2, y = 3;
        int calls = 0, count = 2, cost = 200, heat = 10, weight = 4;
        bool source = false, target = false;
        auto add = [&](long& px, long& py) {
            ++calls;
            if (reject && px == 2 && py == 3) return 1; // occupied/invalid
            source = px == 0 && py == 1;
            target = px == 2 && py == 3;
            ++count; cost += 100; heat += 5; weight += 2;
            return 0;
        };
        REQUIRE(mc2::components::finishGridDrop(x, y, true, 0, 1, add));
        CHECK(calls == (reject ? 2 : 1));
        CHECK(source == reject);
        CHECK(target == !reject);
        CHECK(x == (reject ? 0 : 2));
        CHECK(y == (reject ? 1 : 3));
        CHECK(count == 3);
        CHECK(cost == 300);
        CHECK(heat == 15);
        CHECK(weight == 6);
    }
}

TEST_CASE("components/refused grid drop restores the source without the placement rules") {
    long x = 2, y = 3;
    auto add = [&](long&, long&) { return 1; };
    long restoredX = -1, restoredY = -1;
    auto restore = [&](long& px, long& py) { restoredX = px; restoredY = py; return 0; };
    REQUIRE(mc2::components::finishGridDrop(x, y, true, 0, 1, add, restore));
    CHECK(restoredX == 0);
    CHECK(restoredY == 1);
    CHECK_FALSE(mc2::components::finishGridDrop(x, y, false, 0, 1, add, restore));
}

TEST_CASE("components/launcher size aliases use the base model art") {
    using mc2::components::launcherIcon;
    CHECK(std::string_view(launcherIcon("mcl_mc_clanlrm20rack.tga")) == "mcl_mc_clanlrmrack.tga");
    CHECK(std::string_view(launcherIcon("mcl_mc_lrm15rack.tga")) == "mcl_mc_lrmrack.tga");
    CHECK(std::string_view(launcherIcon("mcl_mc_swarmlrmrack.tga")) == "mcl_mc_swarmlrmrack.tga");
    CHECK(std::string_view(launcherIcon("mcl_mc_clanstreaksrmpack.tga")) == "mcl_mc_clanstreaksrmpack.tga");
    CHECK(std::string_view(launcherIcon("mcl_mc_streaksrm6pack.tga")) == "mcl_mc_streaksrmpack.tga");
    CHECK(std::string_view(launcherIcon("mcl_mc_clansrm6pack.tga")) == "mcl_mc_srmpack.tga");
    CHECK(launcherIcon("mcl_mc_thunderboltmissile.tga") == nullptr);
    CHECK(launcherIcon("mcl_mc_gaussrifle.tga") == nullptr);
}

TEST_CASE("components/a part left out for want of a picture is named with its mech") {
    CHECK(mc2::components::leftOutPartLine("Marauder", 124).find("mech Marauder carries part 124") != std::string::npos);
}

TEST_CASE("components/reset ignores stale storage and preserves unmapped live items") {
    struct Item { unsigned char masterID; };
    struct Slot { bool clearOut; };
    const Item inventory[] = {{1}, {120}, {11}, {122}, {161}};
    const int locations[] = {0, 1, -1, -1, -1};
    const Slot table[] = {{false}, {true}, {true}, {true}, {true}};
    int32_t snapshot[5];
    mc2::components::resetSnapshot(snapshot, inventory, 3, locations, table);
    CHECK(snapshot[0] == 1);
    CHECK(snapshot[1] == 255);
    CHECK(snapshot[2] == 11); // Missing mapping must never access table[-1].
    CHECK(snapshot[3] == 255);
    CHECK(snapshot[4] == 255);
}

TEST_CASE("components/rack sizes and single-missile weapons") {
    using mc2::components::rackSize;
    CHECK(rackSize("LRM5 Rack") == 5);
    CHECK(rackSize("LR Missile/10") == 10);
    CHECK(rackSize("LR Missile/15") == 15);
    CHECK(rackSize("C LR Missile/20") == 20);
    CHECK(rackSize("Streak SRM2 Pack") == 2);
    CHECK(rackSize("SRM2 Pack") == 2);
    CHECK(rackSize("SRM4 Pack") == 4);
    CHECK(rackSize("SRM6 Pack") == 6);
    CHECK(rackSize("Swarm LRM5 Rack") == 5);
    CHECK(rackSize("C SR Missile Pack") == 2);
    CHECK(rackSize("C ST-SR Missile/6") == 6);
    CHECK(rackSize("Thunderbolt Missile") == 1);
    CHECK(rackSize("Anti-Missile System") == 1);
    CHECK(rackSize("LRM99999999") == 1);
}

// Every missile name in the 18 installed mods (briefs/missile-salvo-1-scan.py) with its authored rack.
TEST_CASE("components/rack sizes for every installed-mod missile name") {
    using mc2::components::rackSize;
    struct Row { const char* name; int rack; };
    constexpr Row rows[] = {
        {"MRM10 Rack", 10}, {"Clan MRM10 Rack", 10}, {"MRM20 Rack", 20}, {"MRM30 Rack", 30}, {"MRM40 Rack", 40},
        {"LRM Rack", 5}, {"Clan LRM Rack", 5}, {"Swarm LRM Rack", 5}, {"SRM Pack", 2}, {"Clan SRM Pack", 2},
        {"Streak SRM Pack", 2}, {"Clan Streak SRM Pack", 2}, {"MRM Rack", 10}, {"Clan MRM Rack", 10},
        {"Streak MRM Rack", 10}, {"Clan Streak MRM Rack", 10},
        {"Clan LRM5 Rack", 5}, {"LRM10 Rack", 10}, {"Clan LRM10 Rack", 10}, {"LRM20 Rack", 20}, {"Clan LRM20 Rack", 20},
        {"SRM2 Pack", 2}, {"Clan SRM2 Pack", 2}, {"SRM6 Pack", 6}, {"Clan SRM6 Pack", 6}, {"Clan SRM6", 6},
        {"Streak SRM6 Pack", 6}, {"Clan Streak SRM2 Pack", 2}, {"Clan Streak SRM6 Pack", 6},
        {"Swarm LRM5 Rack", 5}, {"C LR Missile/15", 15}, {"C LR Missile/20", 20}, {"C SR Missile/6", 6},
        {"LR Missile/15", 15}, {"LR Missile/20", 20},
        {"Thunderbolt", 1}, {"Thunderbolt Missile", 1}, {"Heavy Thunderbolt", 1}, {"Scott Rockets", 1},
        {"Quake", 1}, {"TangoBlue", 1}, {"Explosive", 1}, {"Striker Bomb", 1}, {"Hellfire Bomb", 1},
        {"Anti-Missile System", 1}, {"C Anti-Missile System", 1},
    };
    for (const auto& row : rows) CHECK_MESSAGE(rackSize(row.name) == row.rack, row.name);
}

TEST_CASE("components/a salvo splits damage across the bolts that actually launched") {
    using mc2::components::salvoShare;
    CHECK(salvoShare(10.0f, 5) == doctest::Approx(2.0f));
    CHECK(salvoShare(10.0f, 2) == doctest::Approx(5.0f));
    // A pool miss mid-salvo: 3 of 5 launched, so each carries a third and the shot's damage is whole.
    CHECK(salvoShare(9.0f, 3) * 3 == doctest::Approx(9.0f));
    CHECK(salvoShare(7.5f, 1) == doctest::Approx(7.5f));
    CHECK(salvoShare(7.5f, 0) == doctest::Approx(7.5f));
}

// Trigger: missile fire paths (mech/vehicle/turret) and MasterComponent::initEXCEL. The rack size is visual only.
TEST_CASE("components/missile hit damage is the damage column; rack size only sets the visual count") {
    using namespace mc2::components;
    struct Row { const char* name; float damage; bool streak; float hit; int visual; };
    const Row rows[] = {
        {"LRM5 Rack", 3.0f, false, 3.0f, 5},          // stock compbas 120
        {"Swarm LRM5 Rack", 3.0f, false, 3.0f, 5},    // stock compbas 123
        {"Clan LRM5 Rack", 3.0f, false, 3.0f, 5},     // stock compbas 130
        {"SRM2 Pack", 1.0f, false, 1.0f, 2},          // stock compbas 124
        {"Streak SRM2 Pack", 2.0f, true, 2.0f, 2},    // stock compbas 125
        {"Clan Streak SRM2 Pack", 2.0f, true, 2.0f, 2},
        {"LRM20", 7.5f, false, 7.5f, 20},             // mod row: hit is its damage column
        {"LR Missile/15", 4.0f, false, 4.0f, 15},
        {"Thunderbolt Missile", 13.0f, false, 13.0f, 1},
    };
    CHECK(missilesPerHit(1, false) == 1);
    CHECK(missilesPerHit(5, false) == 3);   // the regressed LRM5 multiplier: must never be fed from the rack size
    CHECK(missilesPerHit(2, true) == 2);
    CHECK(missilesPerHit(0, false) == 0);
    for (const auto& r : rows) {
        const MissileRow m = missileRow(r.name);
        CHECK(m.ammoAmount == 1);
        CHECK(missileHitDamage(m.ammoAmount, r.damage, r.streak) == r.hit);
        CHECK(m.rackSize == r.visual);
    }
}

// Trigger: WeaponBolt::splitSalvo spawns rackSize bolts per pull; the render draws one rocket per bolt. The launcher's
// own number is the bolt count, and the rocket-count helper (used for name display) must agree with it.
TEST_CASE("components/bolts per salvo equal the rack size for every stock launcher") {
    using namespace mc2::components;
    struct Row { const char* name; int bolts; };
    const Row rows[] = {
        {"SRM2 Pack", 2}, {"SRM4 Pack", 4}, {"SRM6 Pack", 6}, {"Streak SRM2 Pack", 2}, {"Clan Streak SRM6 Pack", 6},
        {"LRM5 Rack", 5}, {"LRM10 Rack", 10}, {"LRM15 Rack", 15}, {"LRM20 Rack", 20},
        {"Swarm LRM5 Rack", 5}, {"Clan LRM5 Rack", 5}, {"Thunderbolt Missile", 1},
    };
    for (const auto& r : rows) {
        CHECK(rackSize(r.name) == r.bolts);
        CHECK(mc2::missile_model::rocketCountForName(r.name) == r.bolts);
        CHECK(missileRow(r.name).rackSize == r.bolts);
    }
}

TEST_CASE("components/XL moves exactly one speed class") {
    using mc2::components::nextSpeedClass;
    const float base[] = {5, 10, 15, 19, 23, 27, 31, 35};
    for (int i = 0; i < 8; ++i)
        CHECK(nextSpeedClass(base[i]) == base[i == 7 ? 7 : i + 1]);
}

TEST_CASE("components/display speed is positive for every moving class") {
    using mc2::components::displaySpeed;
    const long stock[] = {5, 10, 15, 19, 23, 27, 31, 35};
    const int shown[] = {17, 34, 54, 65, 86, 97, 119, 130};
    for (int i = 0; i < 8; ++i) CHECK(displaySpeed(stock[i]) == shown[i]);
    // Mod chassis classes off the stock ladder (Omega 17, Fafnir 16, Kraken 18) used to show -1.
    int previous = 0;
    for (long c = 1; c <= 60; ++c) {
        REQUIRE(displaySpeed(c).has_value());
        CHECK(*displaySpeed(c) >= previous);
        previous = *displaySpeed(c);
    }
    CHECK(displaySpeed(17).value() > 54);
    CHECK(displaySpeed(17).value() < 65);
    CHECK(!displaySpeed(0).has_value());
}

TEST_CASE("components/AMS honors cooldown ammo and damage") {
    using namespace mc2::components;
    CHECK(defensive(0, 255));
    CHECK_FALSE(defensive(1, 255));
    CHECK_FALSE(defensive(0, 2));
    CHECK(canIntercept(false, 10, 10, 1));
    CHECK_FALSE(canIntercept(false, 10, 9, 1));
    CHECK_FALSE(canIntercept(false, 10, 10, 0));
    CHECK_FALSE(canIntercept(true, 10, 10, 1));
}

TEST_CASE("components/refusal text names the package-chassis reason") {
    using mc2::components::placementRefusal;
    CHECK(std::string_view(placementRefusal(NO_COMPATIBLE_MOUNT)).find("hardpoint") != std::string_view::npos);
    CHECK(std::string_view(placementRefusal(COMPONENT_TOO_HEAVY)).find("payload") != std::string_view::npos);
    CHECK(std::string_view(placementRefusal(JUMPJETS_NOT_ALLOWED)).find("cannot mount jump jets") != std::string_view::npos);
    CHECK(std::string_view(placementRefusal(ONLY_ONE_JUMPJET_ALLOWED)).find("already installed") != std::string_view::npos);
    CHECK(std::string_view(placementRefusal(COMPONENT_TOO_HOT)).find("cooling") != std::string_view::npos);
    CHECK(std::string_view(placementRefusal(COMPONENT_SLOT_FULL)).find("free valid slot") != std::string_view::npos);
    CHECK(std::string_view(placementRefusal(OMNI_ARMOR_FIXED)).find("fixed") != std::string_view::npos);
    CHECK(std::string_view(placementRefusal(OMNI_ARMOR_FIXED)) != std::string_view(placementRefusal(NO_MORE_ARMOR)));
}

// Trigger: component_rules.h pickWeaponAmmoSlot (BattleMech::resetComponents mounts weapons by lab location).
TEST_CASE("components/weapons mount in the lab body location; a lost location removes exactly its items") {
    struct Slot { long bodyLocation; };
    enum { HEAD, CT, LT, RT, LA, RA, LL, RL };
    // 17..: leg slots first (legacy "nothing" slots), then arm/torso slots as in the logistics table.
    const Slot table[] = {{LL}, {LL}, {RL}, {RL}, {RL}, {LA}, {LT}, {CT}, {RT}, {RA}, {LA}, {LT}, {CT}, {RT}, {RA}};
    constexpr std::size_t first = 0, N = sizeof(table) / sizeof(table[0]);
    bool used[N] = {};
    using mc2::components::pickWeaponAmmoSlot;
    // Mad Cat Prime shape: LA laser, RA laser, LT LRM + ammo, RT LRM + ammo.
    const long wanted[] = {LA, RA, LT, LT, RT, RT};
    long slots[6];
    for (int i = 0; i < 6; ++i) {
        const auto picked = pickWeaponAmmoSlot(table, first, used, wanted[i]);
        REQUIRE(picked.has_value());
        slots[i] = static_cast<long>(*picked);
        used[slots[i]] = true;
        CHECK(table[slots[i]].bodyLocation == wanted[i]);
    }
    // Losing the right arm disables exactly the items whose slot is a right-arm slot.
    int lost = 0;
    for (int i = 0; i < 6; ++i) if (table[slots[i]].bodyLocation == RA) { ++lost; CHECK(i == 1); }
    CHECK(lost == 1);
    // Free slots elsewhere cannot satisfy an authored location.
    bool tiny[N] = {};
    for (std::size_t t = 0; t < N; ++t) if (table[t].bodyLocation == RA) tiny[t] = true;
    CHECK_FALSE(pickWeaponAmmoSlot(table, first, tiny, RA).has_value());
    // No location (legacy / stock without data): sequential mount.
    bool none[N] = {};
    CHECK(*pickWeaponAmmoSlot(table, first, none, -1) == 0);
    none[0] = true;
    CHECK(*pickWeaponAmmoSlot(table, first, none, -1) == 1);
    // Everything used: nullopt.
    bool full[N]; for (auto& u : full) u = true;
    CHECK_FALSE(pickWeaponAmmoSlot(table, first, full, LA).has_value());
}

#include "mech_location_table.h"
TEST_CASE("components/stock sequential mount uses the real table; location mode stays off without lab locations") {
    using namespace mc2::loadout;
    using mc2::components::mountedByLocation;
    using mc2::components::pickWeaponAmmoSlot;
    const int stock[] = {-1, -1, -1};
    const int edited[] = {-1, LARM, -1};
    CHECK_FALSE(mountedByLocation(stock));
    CHECK_FALSE(mountedByLocation(std::span<const int>{}));
    CHECK(mountedByLocation(edited));
    // Legacy sequential mount starts at 17: the first five items sit in LEG crit spaces (why a lost leg
    // must not force-disable them on a stock mech).
    bool used[kTableSize] = {};
    const long expectLoc[] = {LLEG, LLEG, RLEG, RLEG, RLEG, LARM};
    for (int i = 0; i < 6; ++i) {
        const auto p = pickWeaponAmmoSlot(kLogisticsTable, 17, used, -1);
        REQUIRE(p.has_value());
        CHECK(*p == static_cast<std::size_t>(17 + i));
        CHECK(kLogisticsTable[*p].bodyLocation == expectLoc[i]);
        used[*p] = true;
    }
    // Lab mode puts a left-arm weapon in a left-arm space, never a leg space.
    bool fresh[kTableSize] = {};
    const auto arm = pickWeaponAmmoSlot(kLogisticsTable, 17, fresh, LARM);
    REQUIRE(arm.has_value());
    CHECK(kLogisticsTable[*arm].bodyLocation == LARM);
    // Every weapon/ammo slot from 22 up is replaceable; 17-21 are not.
    for (int t = 17; t < 22; ++t) CHECK_FALSE(kLogisticsTable[t].clearOut);
    for (int t = 22; t < kTableSize; ++t) CHECK(kLogisticsTable[t].clearOut);
}

#include "call_in_rp.h"
TEST_CASE("components/call-in divides entries between two support tabs") {
    CHECK(mc2::callin::firstPageEnd(10) == 5);
    CHECK(mc2::callin::firstPageEnd(9) == 5);
    CHECK(mc2::callin::firstPageEnd(0) == 0);
}
TEST_CASE("components/strike counts: a mission without them pays with RP, with them each kind runs out alone") {
    mc2::StrikeCounts s;
    s.load([](const char*, long&) { return false; });
    CHECK_FALSE(s.on);
    CHECK(s.affords(0, 7000, 7000));
    CHECK_FALSE(s.affords(0, 7000, 6999));
    s.load([](const char* key, long& n) { n = 1; return std::string(key) == "StrikesSmall"; });
    CHECK(s.on);
    CHECK_FALSE(s.affords(0, 0, 99999));
    CHECK(s.affords(1, 8000, 0));
    --s.left[1];
    CHECK_FALSE(s.affords(1, 8000, 0));
    CHECK((s.shows(1) && s.shows(7) && !s.shows(3)));

    // The mission quick save: a used kind and a kind at 0 come back as they were; without counts nothing is written.
    std::map<std::string, long> file;
    const auto write = [&](const char* key, long n) { file[key] = n; };
    const auto read = [&](const char* key, long& n) { return file.contains(key) && (n = file[key], true); };
    mc2::StrikeCounts used, back;
    used.save(write);
    CHECK(file.empty());
    used.load([](const char* key, long& n) { n = std::string(key) == "StrikesCamera" ? 0 : 4; return true; });
    --used.left[1];
    used.save(write);
    back.load(read);
    CHECK(back.on);
    for (int i = 0; i < 8; ++i) CHECK(back.left[i] == used.left[i]);
    CHECK((back.left[0] == 4 && back.left[1] == 3 && back.left[4] == 0));
}

// Trigger: MasterComponent::initEXCEL master-ID field (corrupt compbase rows).
TEST_CASE("components/master id parse rejects missing, junk and out-of-range ids") {
    CHECK_FALSE(mc2::components::parseMasterId(std::string_view()).has_value());
    CHECK_FALSE(mc2::components::parseMasterId("").has_value());
    CHECK_FALSE(mc2::components::parseMasterId("abc").has_value());
    CHECK_FALSE(mc2::components::parseMasterId("-1").has_value());
    CHECK_FALSE(mc2::components::parseMasterId("1000").has_value());
    CHECK_FALSE(mc2::components::parseMasterId("99999999999999999999").has_value());
    CHECK(mc2::components::parseMasterId("115") == 115);
    CHECK(mc2::components::parseMasterId("0") == 0);
}

// Trigger: compbas_changes.h, cmponent.cpp and logisticsdata_init.cpp (a mod's single cells over the mounted parts table).
TEST_CASE("components/a mod changes single cells of the mounted parts table") {
    using namespace mc2::components;
    auto changes = parseCompbasChanges("id,column,value\r\n200,4,100.00\r\n20,1,Ammo\n201,4,\n7,x,3\n205,4,72\n202,9,5");
    REQUIRE(changes.size() == 4);
    char line[32] = "200,Ammo,Light,1,75.00,NA";
    applyCompbasChanges(changes, line, sizeof(line));
    CHECK(std::string(line) == "200,Ammo,Light,1,100.00,NA");
    char gone[32] = "205,Removed,MG,1,60";
    applyCompbasChanges(changes, gone, sizeof(gone));
    CHECK(std::string(gone) == "205,Removed,MG,1,60");
    char shorter[32] = "202,Ammo,Heavy,1,38";
    applyCompbasChanges(changes, shorter, sizeof(shorter));
    CHECK(std::string(shorter) == "202,Ammo,Heavy,1,38");
    CHECK((changes[0].done && !changes[1].done && !changes[2].done && !changes[3].done));
}

namespace component_form_test {
constexpr int NUM_COMPONENT_FORMS = 20;
const char* ComponentFormString[] = {
    "Simple", "Cockpit", "Sensors", "Actuator", "Engine", "HeatSink", "Weapon", "EnergyWeapon", "BallisticWeapon", "MissileWeapon",
    "Ammo", "JumpJet", "Case", "LifeSupport", "Gyroscope", "PowerAmplifier", "ECM", "Probe", "Jammer", "Bulk", nullptr};
std::expected<int, int> formOf(const char* pBuffer) {
    int Type = -1;
#include "component_form_lookup.inc"
    return Type;
}
}

// Trigger: LogisticsComponent::init type column.
TEST_CASE("components/the type column finds its form in any case, an unknown word fails") {
    using component_form_test::formOf;
    for (const char* text : {"EnergyWeapon", "energyweapon", "ENERGYWEAPON"}) CHECK(formOf(text).value_or(-1) == 7);
    CHECK(formOf("Simple").value_or(-1) == 0);
    CHECK(formOf("bulk").value_or(-1) == 19);
    for (const char* text : {"undefined", "Energy", ""}) CHECK_FALSE(formOf(text).has_value());
}
TEST_CASE("components/a paid purchase is one record: cancel, STOP and a save give back exactly what was paid") {
    // 22000 RP; a truck (3000) is charged, cancelled, and an airstrike (7000) bought in the same frame, then a save, then STOP.
    long rp = 22000;
    mc2::PendingSupport paid;
    mc2::charge(paid, 3000, -1);
    rp -= 3000;
    rp += mc2::takeRefund(paid).points;
    mc2::charge(paid, 7000, -1);
    rp -= 7000;
    CHECK(rp + mc2::pendingSupport(paid, true, false).points == 22000);   // a save written now
    rp += mc2::takeRefund(paid).points;
    CHECK(rp == 22000);
    CHECK((paid.points == 0 && paid.strikeButton == -1));
    CHECK(mc2::takeRefund(paid).points == 0);   // given back once
    // The record never looks at buttons: a full roster greying the truck's button changes nothing, cancel returns the 3000.
    mc2::charge(paid, 3000, -1);
    rp -= 3000;
    rp += mc2::takeRefund(paid).points;
    CHECK(rp == 22000);
    // Dispatch clears the record without a refund: a later STOP gives nothing back.
    mc2::charge(paid, 3000, -1);
    mc2::dispatched(paid);
    CHECK(mc2::takeRefund(paid).points == 0);
    // A strike count is given back as the count, no RP; a craft in flight (placed and paid) or a dispatch saves nothing back.
    mc2::charge(paid, 0, 1);
    CHECK(mc2::pendingSupport(paid, true, false).strikeButton == 1);
    CHECK(mc2::pendingSupport(paid, true, true).strikeButton == -1);
    CHECK(mc2::pendingSupport(paid, false, false).strikeButton == -1);
}

TEST_CASE("support switches of a mission script survive a save: on, off and untouched buttons come back as they were") {
    const std::optional<bool> set[] = {std::nullopt, false, true, std::nullopt};
    const auto text = mc2::switchText(set);
    CHECK(text == "-01-");
    for (size_t i = 0; i < std::size(set); ++i) CHECK(mc2::switchAt(text, i) == set[i]);
    // Nothing switched: no record, so a stock save stays as it was; an older save (no record) and a longer page fall back to the rule.
    CHECK(mc2::switchText(std::vector<std::optional<bool>>(5)).empty());
    CHECK_FALSE(mc2::switchAt("", 0).has_value());
    CHECK_FALSE(mc2::switchAt("01", 7).has_value());
    CHECK_FALSE(mc2::switchAt("x", 0).has_value());
}
