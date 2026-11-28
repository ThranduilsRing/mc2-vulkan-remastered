// Trigger: code/difficulty_estimate.h (lance strength vs mission roster, tier names, AI multiplier).
#include "doctest.h"

#include <string>

#include "difficulty_estimate.h"

using namespace mc2::difficulty;

namespace {
constexpr long kMadCat = 5536;   // Mad Cat Prime from the battle value calculator (test_battle_value golden)
float fourMadCats(float skill = 50.0f) { return 4.0f * mechStrength(kMadCat, skill, skill); }
std::string tierName(float lance, int mission, long ai = 0) { const Tier* t = tierFor(ratio(lance, mission, ai)); return t ? t->name : ""; }
}  // namespace

TEST_CASE("difficulty: stock mission names map to table rows") {
    CHECK(missionIndex("mc2_01") == 0);
    CHECK(missionIndex("mc2_24") == 23);
    CHECK(missionIndex("mc2_25") == -1);
    CHECK(missionIndex("mc2_00") == -1);
    CHECK(missionIndex("tut_01") == -1);
    CHECK(missionIndex("gaea_peaks_01") == -1);
    CHECK(tierFor(ratio(1000.0f, -1, 0)) == nullptr);   // no estimate outside the stock campaign
}

TEST_CASE("difficulty: calibration over all 24 stock missions with four Mad Cats") {
    const float lance = fourMadCats();
    CHECK(lance == doctest::Approx(22144.0f));
    int green = 0;
    for (int m = 0; m < kStockMissions; ++m) {
        CHECK(kMissions[m].units > 0);
        CHECK(kMissions[m].bv > 0);
        const std::string t = tierName(lance, m);
        if (t == "Green") ++green;
        // Four Mad Cats are generally easy, but never read Green or Regular against the late roster.
        if (kMissions[m].bv > 60000) CHECK((t == "Veteran" || t == "Elite" || t == "Kerensky's Wrath"));
    }
    CHECK(tierName(lance, 23) == "Veteran");   // the last mission is not easy
    CHECK(green >= 6);                         // the early campaign reads easy
    CHECK(tierName(lance, 0) == "Green");
}

TEST_CASE("difficulty: a lance of starting mechs reads Green on the first mission and hard on the last") {
    const float start = mechStrength(1355, 50, 50) + mechStrength(809, 50, 50) + mechStrength(809, 50, 50);
    CHECK(tierName(start, 0) == "Green");
    CHECK(tierName(start, 23) == "Kerensky's Wrath");
}

TEST_CASE("difficulty: stronger AI and better pilots move the tier the right way") {
    const float lance = fourMadCats();
    for (int m : {5, 10, 16, 23}) {
        float last = ratio(lance, m, 0);
        for (long ai : {2L, 3L, 4L, 5L}) {
            const float r = ratio(lance, m, ai);
            CHECK(r < last);   // each TechBrain level is harder than the one before
            last = r;
        }
    }
    CHECK(ratio(lance, 10, 1) < ratio(lance, 10, 0));
    CHECK(ratio(fourMadCats(90.0f), 10, 0) > ratio(fourMadCats(10.0f), 10, 0));
    CHECK(skillFactor(0, 0) == doctest::Approx(0.8f));
    CHECK(skillFactor(100, 100) == doctest::Approx(1.2f));
    CHECK(tierName(lance, 10, 5) != tierName(lance, 10, 0));
}

TEST_CASE("difficulty: tier table is ordered easiest to hardest and ends at zero") {
    for (std::size_t i = 1; i < std::size(kTiers); ++i) CHECK(kTiers[i].minRatio < kTiers[i - 1].minRatio);
    CHECK(kTiers[std::size(kTiers) - 1].minRatio == 0.0f);
    CHECK(std::string(tierFor(0.01f)->name) == "Kerensky's Wrath");
}
