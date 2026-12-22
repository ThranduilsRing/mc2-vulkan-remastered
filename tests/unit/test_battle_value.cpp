#include "doctest.h"
#include "battle_value.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>

namespace {
mc2bv::Profile profile() {
    std::ifstream file(MC2_REPO_ROOT + "/data/defs/rules/battle_value.fit");
    const auto p = mc2bv::readProfile(file);
    REQUIRE(p.has_value());
    return *p;
}
// Profile v1 (ammo-aware), the rule set the golden classes below were pinned under; the shipped profile is v2.
mc2bv::Profile v1Profile() {
    mc2bv::Profile p;
    p.version = 1; p.armor = 2.0; p.structure = 1.5; p.defensiveEquipment = 1.0; p.defenseSpeed = 0.01; p.jump = 0.05;
    p.offenseSpeed = 0.005; p.unsustained = 0.25; p.ammoPerShot = 0.002; p.ammoCap = 0.10; p.vehiclePerRating = 1.5;
    return p;
}
struct Fixture {
    const char* name;
    mc2bv::Layout layout;
    mc2bv::Variant variant;
    mc2bv::Components components;
    int expected;
};
std::vector<Fixture> fixtures() {
    // Stock misc.fst Prime loadouts: lab total armor (base + Bulk), structure,
    // speed class, sink budget minus jump heat; compbas BR/heat/ammo shots.
    // Marauder uses the in-repo bt2018 recipe and balance profile v1.
    using W = mc2bv::Weapon;
    const auto energy = [](double br, double heat) { return W{br, heat, std::nullopt}; };
    std::vector<Fixture> f{
        {"Flea / Fire Ant Prime (light)", {80, 51}, {27, 0, 22}, {}, 809},
        {"Bushwacker Prime (medium)", {144, 91}, {23, 0, 27}, {}, 2279},
        {"Hunchback Prime", {144, 83}, {19, 1, 17}, {}, 1355},
        {"Mad Cat Prime (heavy, Clan)", {226, 114}, {23, 0, 61}, {}, 5536},
        {"Atlas Prime (assault)", {304, 152}, {15, 0, 43}, {}, 3763},
        {"bt2018 Marauder MAD-3R", {110, 114}, {19, 0, 64}, {}, 1953}
    };
    auto add = [&](int index, W w, int count) {
        for (int i = 0; i < count; ++i) f[index].components.weapons.push_back(w);
    };
    add(0, energy(104.72, 7), 3); add(0, energy(44.77, 0), 3);
    add(1, {419.13, 2, 39}, 1); add(1, energy(441.04, 10), 1);
    add(1, {174.46, 2, 24}, 3); add(1, energy(44.77, 0), 3);
    add(2, energy(91.82, 3), 2); add(2, {545.11, 7, 38}, 1);
    add(3, energy(952.79, 15), 2); add(3, energy(222.04, 5), 3);
    add(3, {348.92, 4, 47}, 4); add(3, energy(44.77, 0), 4);
    add(4, energy(174.46, 5), 4); add(4, {174.46, 2, 24}, 4);
    add(4, {103.76, 2, 68}, 4); add(4, {545.11, 7, 38}, 1);
    add(4, energy(44.77, 0), 3);
    add(5, energy(441.04, 10), 2); add(5, energy(91.82, 3), 2);
    add(5, {266.32, 1, 75}, 1);
    return f;
}
}

TEST_CASE("battle_value/golden stock classes, Clan and bt2018") {
    const auto p = v1Profile();
    const auto f = fixtures();
    for (const auto& v : f) {
        INFO(v.name);
        CHECK(mc2bv::compute(v.layout, v.variant, v.components, p) == v.expected);
    }
    CHECK(f[4].expected > f[2].expected);
    CHECK(f[2].expected > f[0].expected);
}

TEST_CASE("battle_value/armor and usable weapons monotonic even when overheated") {
    const auto p = v1Profile();
    for (const auto& v : fixtures()) {
        const auto base = mc2bv::compute(v.layout, v.variant, v.components, p);
        CHECK(mc2bv::compute(v.layout, v.variant, {}, p) > 0);
        CHECK(mc2bv::compute(v.layout, v.variant, {}, p) < base);
        for (int amount = 1; amount <= 100; ++amount) {
            auto l = v.layout; l.armor += amount;
            CHECK(mc2bv::compute(l, v.variant, v.components, p) >= base);
            auto c = v.components;
            c.weapons.push_back({double(amount), double(amount * 7), std::nullopt});
            CHECK(mc2bv::compute(v.layout, v.variant, c, p) >= base);
            std::reverse(c.weapons.begin(), c.weapons.end());
            CHECK(mc2bv::compute(v.layout, v.variant, c, p) >= base);
        }
    }
}

TEST_CASE("battle_value/heat discount, ammo usability and per weapon cap") {
    const auto p = v1Profile();
    const mc2bv::Layout l{100, 50};
    const mc2bv::Components c{{{100, 10, std::nullopt}}, 0};
    CHECK(mc2bv::compute(l, {19, 0, 0}, c, p) < mc2bv::compute(l, {19, 0, 10}, c, p));
    CHECK(mc2bv::compute(l, {}, {{{100, 0, 0}}, 0}, p) == mc2bv::compute(l, {}, {}, p));
    CHECK(mc2bv::compute(l, {}, {{{100, 0, 50}}, 0}, p) ==
          mc2bv::compute(l, {}, {{{100, 0, 5000}}, 0}, p));
    CHECK(mc2bv::compute(l, {}, {{{100, 0, 1}}, 0}, p) <
          mc2bv::compute(l, {}, {{{100, 0, 50}}, 0}, p));
    CHECK(mc2bv::compute(l, {}, {{{100, 0, 5000}, {100, 0, 0}}, 0}, p) ==
          mc2bv::compute(l, {}, {{{100, 0, 50}}, 0}, p));
}

TEST_CASE("battle_value/profile and invalid input validation") {
    const auto p = profile();
    CHECK(p.version == 2);
    for (const char* text : {"", "l BvProfile = 2", "l BvProfile = 1\nl BvProfile = 1", "f Armor = nan"}) {
        std::istringstream in(text);
        CHECK_FALSE(mc2bv::readProfile(in).has_value());
    }
    // A mod profile without VehiclePerRating defaults to 1.5 instead of failing closed.
    std::ifstream stock(MC2_REPO_ROOT + "/data/defs/rules/battle_value.fit");
    std::string line, legacy;
    while (std::getline(stock, line)) if (line.find("VehiclePerRating") == std::string::npos) legacy += line + "\n";
    std::istringstream legacyIn(legacy);
    const auto lp = mc2bv::readProfile(legacyIn);
    REQUIRE(lp.has_value());
    CHECK(lp->vehiclePerRating == 1.5);
    CHECK_THROWS_AS(mc2bv::compute({-1, 0}, {}, {}, p), std::invalid_argument);
    CHECK_THROWS_AS(mc2bv::compute({}, {}, {{{1, -1, std::nullopt}}, 0}, p), std::invalid_argument);
    CHECK_THROWS_AS(mc2bv::compute({}, {}, {{{1, 0, -1}}, 0}, v1Profile()), std::invalid_argument);
    CHECK_THROWS_AS(mc2bv::compute({std::numeric_limits<double>::infinity(), 0}, {}, {}, p), std::invalid_argument);
    CHECK(mc2bv::compute({1e300, 0}, {}, {}, p) == std::numeric_limits<int>::max());
}

TEST_CASE("battle_value/vehicle profile rates a BattleRating on the mech scale") {
    const auto p = profile();
    CHECK(p.vehiclePerRating > 0);
    CHECK(mc2bv::vehicleValue(0, p) == 0);
    CHECK(std::abs(mc2bv::vehicleValue(100, p) - 2 * mc2bv::vehicleValue(50, p)) <= 1); // linear in rating; each side rounds to an int
    CHECK_THROWS_AS(mc2bv::vehicleValue(-1, p), std::invalid_argument);
}

namespace {
// One stock weapon row: damage, missiles landing per volley, recycle, band, lab heat (compbas.csv columns).
struct Gun { double damage, missiles, recycle; const char* band; double heat; int count; };
int stockValue(const std::vector<Gun>& guns, double armor, double structure, double speed, double jump, double budget) {
    const auto p = profile();
    mc2bv::Components c;
    c.sensor = 1; // Standard Sensors
    for (const auto& g : guns) {
        const double reach = !std::strcmp(g.band, "long") ? p.rangeLong : !std::strcmp(g.band, "medium") ? p.rangeMedium : p.rangeShort;
        for (int i = 0; i < g.count; ++i)
            c.weapons.push_back({mc2bv::weaponRating(g.damage, g.missiles, g.recycle, reach, p), g.heat, std::nullopt});
    }
    return mc2bv::compute({armor, structure}, {speed, jump, budget}, c, p);
}
}

// The three units the owner named, from the stock chassis CSVs. Python tools/battle_value.py pins the same totals
// (scripts/tests/test_battle_value.py::test_atlas_madcat_urbanmech_are_pinned), so the two implementations cannot drift.
TEST_CASE("battle_value/v2 pins Atlas, Mad Cat and Urbanmech to the offline tool") {
    CHECK(stockValue({{3, 3, 9.5, "long", 2, 4}, {2, 2, 3.3, "short", 2, 4}, {2.5, 1, 4.2, "medium", 5, 4},
                      {12, 1, 5.88, "short", 7, 1}, {1, 1, 2.5, "short", 0, 3}}, 304, 152, 15, 0, 43) == 3073);
    CHECK(stockValue({{7, 1, 4.55, "long", 15, 2}, {2.5, 1, 3.3, "medium", 5, 3}, {3, 3, 4.75, "long", 4, 4},
                      {1, 1, 2.5, "short", 0, 4}}, 226, 114, 23, 0, 61) == 3500);
    CHECK(stockValue({{2.5, 1, 4.2, "short", 3, 2}, {6, 1, 5.7, "medium", 2, 1}}, 80, 51, 15, 1, 15) == 634);
}

TEST_CASE("battle_value/v2 weapon value is damage rate and reach, a missile volley is the rack that lands") {
    const auto p = profile();
    // 100 * damage / recycle * sqrt(range / 60): doubling reach by four doubles the value, a half recycle doubles it.
    CHECK(mc2bv::weaponRating(2, 1, 1, 60, p) == doctest::Approx(200));
    CHECK(mc2bv::weaponRating(2, 1, 1, 240, p) == doctest::Approx(400));
    CHECK(mc2bv::weaponRating(2, 1, 0.5, 60, p) == doctest::Approx(400));
    CHECK(mc2bv::weaponRating(2, 3, 1, 60, p) == doctest::Approx(600));
    CHECK_THROWS_AS(mc2bv::weaponRating(1, 1, 0, 60, p), std::invalid_argument);
}

TEST_CASE("battle_value/v2 heat past the sink budget keeps half value, and never lowers the total") {
    const auto p = profile();
    const mc2bv::Layout l{100, 50};
    const mc2bv::Components one{{{1000, 10, std::nullopt}}};
    const int fits = mc2bv::compute(l, {19, 0, 10}, one, p);
    const int overheated = mc2bv::compute(l, {19, 0, 0}, one, p);
    const int none = mc2bv::compute(l, {19, 0, 10}, {}, p);
    CHECK(overheated > none);
    CHECK(fits - none == doctest::Approx(2 * (overheated - none)).epsilon(0.01));
    // Adding a weapon never reduces the value, whatever the order.
    mc2bv::Components two = one;
    two.weapons.push_back({1, 40, std::nullopt});
    CHECK(mc2bv::compute(l, {19, 0, 10}, two, p) >= fits);
    // Ammo plays no part in v2.
    mc2bv::Components ammo{{{1000, 10, 0.0}}};
    CHECK(mc2bv::compute(l, {19, 0, 10}, ammo, p) == fits);
}

TEST_CASE("battle_value/v2 ecm and sensors raise defense and offense, sensors cap") {
    const auto p = profile();
    const mc2bv::Layout l{100, 50};
    mc2bv::Components base{{{1000, 0, std::nullopt}}};
    const int plain = mc2bv::compute(l, {}, base, p);
    auto ecm = base; ecm.ecm = 2;
    CHECK(mc2bv::compute(l, {}, ecm, p) > plain);
    auto sensor = base; sensor.sensor = 800;
    auto capped = base; capped.sensor = 5000;
    CHECK(mc2bv::compute(l, {}, sensor, p) > plain);
    CHECK(mc2bv::compute(l, {}, capped, p) == mc2bv::compute(l, {}, sensor, p));
}

namespace {
// Canon profile v3 through the same readProfile path as a mod's battle_value.fit (the shipped sample file).
mc2bv::Profile canonProfile() {
    std::ifstream file(MC2_REPO_ROOT + "/data/defs/rules/battle_value.canon.sample.fit");
    const auto p = mc2bv::readProfile(file);
    REQUIRE(p.has_value());
    REQUIRE(p->version == 3);
    return *p;
}
}

// Synthetic loads, tabletop terms (Sarna "Battle Value 2" rules): defense = (armor*2.5 + structure*1.5 + equipment) * (1 + TMM/10),
// offense = weapon BV (heat-ordered, half past the heat efficiency) * speed factor round2((1 + (MP - 5)/10)^1.2), total round half up.
// Weapon BV and heat from the Sarna equipment tables: Medium Laser 46/3, Large Laser 123/8, AC/10 123/3, PPC 176/10.
// Expected values hand-computed from those rules (no MW5/BT data extracted).
TEST_CASE("battle_value/v3 canon reproduces three tabletop vectors exactly") {
    const auto p = canonProfile();
    const auto load = [](std::initializer_list<mc2bv::Weapon> w, double equipment = 0) {
        mc2bv::Components c; c.weapons = w; c.defensiveEquipment = equipment; return c;
    };
    // A: 100 armor, 50 structure, run 5 (TMM 2 -> 1.2, speed factor 1.00), two Medium Lasers within 14 heat:
    //    defense 325*1.2 = 390, offense 92*1.00 = 92 -> 482.
    CHECK(mc2bv::compute({100, 50}, {5, 0, 14}, load({{46, 3}, {46, 3}}), p) == 482);
    // B: 200/100, run 4 (TMM 1 -> 1.1, SF round2(0.9^1.2 = 0.8812) = 0.88), PPC, AC/10, LL, ML at 14 heat:
    //    sorted 176(10) 123(3) 123(8) 46(3): cumulative 10, 13 full; 21, 24 half -> 176+123+61.5+23 = 383.5;
    //    defense 650*1.1 = 715, offense 383.5*0.88 = 337.48 -> 1052.48 -> 1052.
    CHECK(mc2bv::compute({200, 100}, {4, 0, 14}, load({{46, 3}, {123, 8}, {176, 10}, {123, 3}}), p) == 1052);
    // C: 150/75 + 10 equipment, run 6 jump 5 (TMM max(2, 2+1) = 3 -> 1.3; MP 6+3 = 9, SF round2(1.4^1.2 = 1.4974) = 1.50),
    //    2 Large Lasers + Medium Laser at 12 heat: 123 + 61.5 + 23 = 207.5; defense 497.5*1.3 = 646.75, offense 311.25 -> 958.
    CHECK(mc2bv::compute({150, 75}, {6, 5, 12}, load({{123, 8}, {46, 3}, {123, 8}}, 10), p) == 958);
    // Repeat run and weapon order are identical.
    const auto a = load({{176, 10}, {123, 8}, {123, 3}, {46, 3}});
    auto b = a; std::reverse(b.weapons.begin(), b.weapons.end());
    CHECK(mc2bv::compute({200, 100}, {4, 0, 14}, a, p) == mc2bv::compute({200, 100}, {4, 0, 14}, b, p));
    CHECK(mc2bv::compute({200, 100}, {4, 0, 14}, a, p) == 1052);
}

// Without a canon file the shipped v2 profile is selected and its results are unchanged (pinned totals above, plus this fixture).
TEST_CASE("battle_value/legacy profile results are untouched by the canon mode") {
    const auto p = profile();
    CHECK(p.version == 2);
    CHECK(mc2bv::compute({100, 50}, {19, 0, 10}, {{{1000, 10, std::nullopt}}}, p) == 1482);
}
