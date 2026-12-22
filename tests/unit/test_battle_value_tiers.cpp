#include "doctest.h"
#include "battle_value.h"
#include "battle_value_tiers.h"
#include "difficulty_estimate.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
mc2bv::Profile profile() {
    std::ifstream file(MC2_REPO_ROOT + "/data/defs/rules/battle_value.fit");
    const auto p = mc2bv::readProfile(file);
    REQUIRE(p.has_value());
    return *p;
}

mc2bv::tiers::Table loadStock() {
    std::ifstream file(MC2_REPO_ROOT + "/data/defs/ui/battle_value_tiers.fit");
    const auto t = mc2bv::tiers::readTable(file);
    REQUIRE(t.has_value());
    return *t;
}

std::string stockText() {
    std::ifstream file(MC2_REPO_ROOT + "/data/defs/ui/battle_value_tiers.fit");
    REQUIRE(file.good());
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

bool accepts(const std::string& text) {
    std::istringstream input(text);
    return mc2bv::tiers::readTable(input).has_value();
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
    return text;
}

std::string tierAt(const mc2bv::tiers::Table& table, double ratio) {
    const auto tier = mc2bv::tiers::tierFor(table, ratio);
    REQUIRE(tier.has_value());
    return table.tiers[*tier].name;
}
} // namespace

// Stock campaign (mc2_01 .. mc2_24, campaign.fit FileName rows): every one needs a tier row for the mission-select label.
TEST_CASE("battle_value_tiers/every stock campaign mission has a tier row") {
    const auto table = loadStock();
    for (int n = 1; n <= 24; ++n) {
        char id[16];
        std::snprintf(id, sizeof id, "mc2_%02d", n);
        INFO("missing stock mission row: " << id);
        const auto at = mc2bv::tiers::findMission(table, id);
        REQUIRE(at.has_value());
        CHECK_FALSE(table.missions[*at].tier.empty());
    }
    CHECK_FALSE(mc2bv::tiers::findMission(table, "not_a_mission").has_value());
}

TEST_CASE("battle_value_tiers/loader accepts the shipped stock table") {
    const auto table = loadStock();
    CHECK(table.version == 2);
    CHECK(table.referenceMechs == 4);
    CHECK(table.referenceMech == 3);
    CHECK(table.referenceSkill == doctest::Approx(50.0));
    CHECK(table.engagementShare == doctest::Approx(0.22));
    CHECK(table.skillFloor == doctest::Approx(0.8));
    CHECK(table.skillSpan == doctest::Approx(0.4));
    CHECK(table.mechs.size() == 5);
    CHECK(table.tiers.size() == 5);
    CHECK(table.missions.size() == 24);
    CHECK(table.mechs[0].name == "Fire Ant Prime");
    CHECK(table.mechs[1].name == "Hunchback Prime");
    CHECK(table.mechs[2].name == "Urbanmech Prime");
    CHECK(table.mechs[3].name == "Mad Cat Prime");
    CHECK(table.mechs[4].name == "Atlas Prime");
    for (int i = 0; i < 24; ++i) {
        char id[16];
        std::snprintf(id, sizeof(id), "mc2_%02d", i + 1);
        CHECK(table.missions[static_cast<std::size_t>(i)].id == id);
    }
    const auto seventh = mc2bv::tiers::findMission(table, "mc2_07");
    REQUIRE(seventh.has_value());
    CHECK(table.missions[*seventh].units == 52);
    CHECK_FALSE(mc2bv::tiers::findMission(table, "mc2_25").has_value());
    CHECK_FALSE(mc2bv::tiers::findMission(table, "").has_value());

    CHECK(mc2bv::tiers::referenceLanceStrength(table) == doctest::Approx(14000.0));
    const auto& first = table.missions.front();
    CHECK(mc2bv::tiers::referenceRatio(table, first, 0) == doctest::Approx(14000.0 / (3520.0 * 0.22)));
    CHECK(mc2bv::tiers::referenceRatio(table, first, 99) == mc2bv::tiers::referenceRatio(table, first, 5));
    CHECK(mc2bv::tiers::referenceRatio(table, first, -3) == mc2bv::tiers::referenceRatio(table, first, 0));
    mc2bv::tiers::Mission noLegacy;
    noLegacy.legacyBv = 0;
    CHECK(mc2bv::tiers::referenceRatio(table, noLegacy, 0) == 0.0);

    CHECK_FALSE(mc2bv::tiers::tierFor(table, 0.0).has_value());
    CHECK_FALSE(mc2bv::tiers::tierFor(table, -1.0).has_value());
    CHECK(tierAt(table, 1.8) == "Green");     // reaching MinRatio takes the tier
    CHECK(tierAt(table, 1.79) == "Regular");
    CHECK(tierAt(table, 0.01) == "Ace");      // positive ratio always lands in the last tier
}

TEST_CASE("battle_value_tiers/loader rejects malformed tables") {
    const std::string text = stockText();
    CHECK_FALSE(accepts(""));
    CHECK_FALSE(accepts(replaced(text, "l TableVersion = 2", "l TableVersion = 2\nl TableVersion = 2")));
    CHECK_FALSE(accepts(replaced(text, "l TableVersion = 2", "l TableVersion = 2\nf BogusKey = 1")));
    CHECK_FALSE(accepts(replaced(text, "f SkillSpan = 0.4\n", "")));
    CHECK_FALSE(accepts(replaced(text, "l MissionCount = 24", "l MissionCount = 23")));
    CHECK_FALSE(accepts(replaced(text, "f Bv = 692.850493", "f Bv = -692.850493")));
    CHECK_FALSE(accepts(replaced(text, "f Bv = 692.850493", "f Bv = 692.850493x")));
    CHECK_FALSE(accepts(replaced(text, "f EngagementShare = 0.22", "f EngagementShare = 0")));   // the ratio divides by it
    CHECK_FALSE(accepts(replaced(text, "f AiMultiplier3 = 1.25", "f AiMultiplier3 = 0")));
    CHECK_FALSE(accepts(replaced(text, "l ReferenceMech = 3", "l ReferenceMech = 5")));         // out of range
    std::string unsorted =replaced(text, "f MinRatio = 1.8", "f MinRatio = 9.9");
    unsorted = replaced(unsorted, "f MinRatio = 1.2", "f MinRatio = 1.8");
    unsorted = replaced(unsorted, "f MinRatio = 9.9", "f MinRatio = 1.2");
    CHECK_FALSE(accepts(unsorted));
}

TEST_CASE("battle_value_tiers/loader gates on version 2 and a positive finite C-bills per BV rate") {
    const std::string text = stockText();
    const std::string rate = "f CbillsPerBv = 46.640324";
    CHECK(accepts(text));
    CHECK_FALSE(accepts(replaced(text, "l TableVersion = 2", "l TableVersion = 1")));
    CHECK_FALSE(accepts(replaced(text, rate + "\n", "")));
    CHECK_FALSE(accepts(replaced(text, rate, "f CbillsPerBv = 0")));
    CHECK_FALSE(accepts(replaced(text, rate, "f CbillsPerBv = -46.640324")));
    CHECK_FALSE(accepts(replaced(text, rate, "f CbillsPerBv = nan")));
}

TEST_CASE("battle_value_tiers/estimatedCbills converts the offline BV split at the table rate") {
    auto table = loadStock();
    const auto m = mc2bv::tiers::findMission(table, "mc2_01");
    REQUIRE(m.has_value());
    const auto& mission = table.missions[*m];
    // (12047.847 + 0 + 496) * 46.640324 = 585049.09 (hand computed)
    CHECK(mc2bv::tiers::estimatedCbills(table, mission) == 585049);

    mc2bv::tiers::Mission probe;
    probe.mobileBv = 10.0;
    probe.staticBv = 0.4;
    probe.waveBv = 0.1;
    table.cbillsPerBv = 2.0;
    CHECK(mc2bv::tiers::estimatedCbills(table, probe) == 21); // 10.5 * 2, exact
    table.cbillsPerBv = 1.0;
    CHECK(mc2bv::tiers::estimatedCbills(table, probe) == 11); // 10.5 rounds half away from zero
    probe.mobileBv = 10.0, probe.staticBv = 0.2, probe.waveBv = 0.2;
    CHECK(mc2bv::tiers::estimatedCbills(table, probe) == 10); // 10.4 rounds down

    table.cbillsPerBv = 0.0;
    CHECK(mc2bv::tiers::estimatedCbills(table, probe) == 0);
    table.cbillsPerBv = 46.64;
    probe.mobileBv = probe.staticBv = probe.waveBv = 0.0;
    CHECK(mc2bv::tiers::estimatedCbills(table, probe) == 0);
}

TEST_CASE("battle_value_tiers/loader rejects duplicate mission ids and unknown tiers") {
    const std::string text = stockText();
    CHECK_FALSE(accepts(replaced(text, "st Id = \"mc2_02\"", "st Id = \"mc2_01\"")));
    CHECK_FALSE(accepts(replaced(text, "st Tier = \"Green\"", "st Tier = \"Purple\"")));
}

// A comma-decimal locale must not change how the table's '.' numbers parse.
TEST_CASE("battle_value_tiers/loader ignores the C locale decimal separator") {
    const std::string saved = std::setlocale(LC_NUMERIC, nullptr);
    const char* candidates[] = {"de_DE.UTF-8", "de_DE", "German_Germany.1252", "fr_FR.UTF-8", "fr_FR"};
    bool commaLocale = false;
    for (const char* name : candidates)
        if (std::setlocale(LC_NUMERIC, name) && std::localeconv()->decimal_point[0] == ',') {
            commaLocale = true;
            break;
        }
    const bool ok = accepts(stockText());
    std::setlocale(LC_NUMERIC, saved.c_str());
    if (!commaLocale) MESSAGE("no comma-decimal locale installed; locale case not exercised");
    CHECK(ok);
}

// The shipped table must not drift from the live estimator it mirrors: same mission rows,
// tiers and constants, and the reference lance must read the stored tier on every mission.
TEST_CASE("battle_value_tiers/table matches the live difficulty estimator") {
    const auto table = loadStock();
    REQUIRE(table.missions.size() == mc2::difficulty::kStockMissions);
    for (std::size_t i = 0; i < table.missions.size(); ++i) {
        CHECK(table.missions[i].units == mc2::difficulty::kMissions[i].units);
        CHECK(table.missions[i].legacyBv == mc2::difficulty::kMissions[i].bv);
    }
    REQUIRE(table.tiers.size() == std::size(mc2::difficulty::kTiers));
    for (std::size_t i = 0; i < table.tiers.size(); ++i) {
        CHECK(table.tiers[i].name == mc2::difficulty::kTiers[i].name);
        CHECK(table.tiers[i].minRatio == doctest::Approx(mc2::difficulty::kTiers[i].minRatio));
    }
    CHECK(table.engagementShare == doctest::Approx(mc2::difficulty::kEngagementShare));
    CHECK(table.skillFloor == doctest::Approx(mc2::difficulty::kSkillFloor));
    CHECK(table.skillSpan == doctest::Approx(mc2::difficulty::kSkillSpan));
    for (int i = 0; i < 6; ++i)
        CHECK(table.aiMultiplier[i] == doctest::Approx(mc2::difficulty::kAiMultiplier[i]));
    CHECK(mc2bv::tiers::referenceLanceStrength(table) ==
          doctest::Approx(4 * mc2::difficulty::mechStrength(3500, 50.0f, 50.0f)));

    const float lance = 4.0f * mc2::difficulty::mechStrength(3500, 50.0f, 50.0f);
    for (int i = 0; i < mc2::difficulty::kStockMissions; ++i) {
        const auto& mission = table.missions[static_cast<std::size_t>(i)];
        const double ratio = mc2bv::tiers::referenceRatio(table, mission, 0);
        const float liveRatio = mc2::difficulty::ratio(lance, i, 0);
        CHECK(ratio == doctest::Approx(static_cast<double>(liveRatio)).epsilon(1e-4));
        const auto tier = mc2bv::tiers::tierFor(table, ratio);
        const mc2::difficulty::Tier* liveTier = mc2::difficulty::tierFor(liveRatio);
        REQUIRE(tier.has_value());
        REQUIRE(liveTier != nullptr);
        CHECK(table.tiers[*tier].name == mission.tier);
        CHECK(table.tiers[*tier].name == liveTier->name);
    }
}

// The mobile/static/wave split is the offline model's own accounting, a different model from
// LegacyBv: assert it is well-formed data, never that it adds up to the legacy total.
TEST_CASE("battle_value_tiers/mobile static wave split is finite data, not the legacy total") {
    const auto table = loadStock();
    for (const auto& m : table.missions) {
        CHECK(std::isfinite(m.mobileBv));
        CHECK(std::isfinite(m.staticBv));
        CHECK(std::isfinite(m.waveBv));
        CHECK(m.mobileBv >= 0);
        CHECK(m.staticBv >= 0);
        CHECK(m.waveBv >= 0);
        CHECK(m.mobileBv + m.staticBv + m.waveBv > 0);
    }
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
} // namespace

// Each shipped Mech row must be the calculator's value for that stock loadout, profile v2,
// so the table and the offline tool cannot drift apart (same pin as test_battle_value.cpp).
TEST_CASE("battle_value_tiers/stock mech BV recomputes from the stock weapon rows") {
    const auto table = loadStock();
    REQUIRE(table.mechs.size() == 5);
    CHECK(table.mechs[0].name == "Fire Ant Prime");
    CHECK(table.mechs[1].name == "Hunchback Prime");
    CHECK(table.mechs[2].name == "Urbanmech Prime");
    CHECK(table.mechs[3].name == "Mad Cat Prime");
    CHECK(table.mechs[4].name == "Atlas Prime");
    CHECK(stockValue({{3.5, 1, 5.8, "short", 7, 3}, {1, 1, 2.5, "short", 0, 3}},
                     80, 51, 27, 0, 22) == std::lround(table.mechs[0].bv));
    CHECK(stockValue({{2.5, 1, 4.2, "short", 3, 2}, {12, 1, 5.88, "short", 7, 1}},
                     144, 83, 19, 1, 17) == std::lround(table.mechs[1].bv));
    CHECK(stockValue({{2.5, 1, 4.2, "short", 3, 2}, {6, 1, 5.7, "medium", 2, 1}},
                     80, 51, 15, 1, 15) == std::lround(table.mechs[2].bv));
    CHECK(stockValue({{7, 1, 4.55, "long", 15, 2}, {2.5, 1, 3.3, "medium", 5, 3},
                      {3, 3, 4.75, "long", 4, 4}, {1, 1, 2.5, "short", 0, 4}},
                     226, 114, 23, 0, 61) == std::lround(table.mechs[3].bv));
    CHECK(stockValue({{2.5, 1, 4.2, "medium", 5, 4}, {3, 3, 9.5, "long", 2, 4},
                      {2, 2, 3.3, "short", 2, 4}, {12, 1, 5.88, "short", 7, 1},
                      {1, 1, 2.5, "short", 0, 3}},
                     304, 152, 15, 0, 43) == std::lround(table.mechs[4].bv));
}
