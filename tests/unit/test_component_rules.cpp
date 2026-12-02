// Trigger: component_rules.h and the mech/loadout/projectile component consumers.
#include "doctest.h"
#include "component_rules.h"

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
    CHECK(rackSize("C SR Missile Pack") == 1);
    CHECK(rackSize("C ST-SR Missile/6") == 6);
    CHECK(rackSize("Thunderbolt Missile") == 1);
    CHECK(rackSize("Anti-Missile System") == 1);
    CHECK(rackSize("LRM99999999") == 1);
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
    // A second item for a full location falls back to the first free slot, never overflows.
    bool tiny[N] = {};
    for (std::size_t t = 0; t < N; ++t) if (table[t].bodyLocation == RA) tiny[t] = true;
    const auto fallback = pickWeaponAmmoSlot(table, first, tiny, RA);
    REQUIRE(fallback.has_value());
    CHECK(table[*fallback].bodyLocation != RA);
    // No location (legacy / stock without data): sequential mount.
    bool none[N] = {};
    CHECK(*pickWeaponAmmoSlot(table, first, none, -1) == 0);
    none[0] = true;
    CHECK(*pickWeaponAmmoSlot(table, first, none, -1) == 1);
    // Everything used: nullopt.
    bool full[N]; for (auto& u : full) u = true;
    CHECK_FALSE(pickWeaponAmmoSlot(table, first, full, LA).has_value());
}
