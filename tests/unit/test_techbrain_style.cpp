// Trigger: code/techbrain_style.h (unit AI styles: the data file reader and what a style changes in a TechBrain decision).
#include "doctest.h"

#include "techbrain_style.h"
#include <fstream>
#include <sstream>
#include <string>

using namespace mc2::techbrain;

TEST_CASE("unit style: the default style leaves every TechBrain decision as it was") {
    const Style d;
    const Candidate c[] = {{1, 100, 0.9f, 2, 50}, {2, 120, 0.3f, 0, 80}, {3, 140, 1.0f, 1, 400}};
    for (TargetMode m : {TargetMode::Nearest, TargetMode::Weakest, TargetMode::Focus, TargetMode::Threat})
        CHECK(pickTargetStyled(c, m, d) == pickTarget(c, m));
    for (int level = 0; level < kLevelCount; ++level) {
        float out[kTacticCount];
        styleWeights(kLevels[level].weights, d, out);
        for (int i = 0; i < kTacticCount; ++i) CHECK(out[i] == kLevels[level].weights[i]);
        CHECK(kLevels[level].moraleScale * d.moraleLoss == kLevels[level].moraleScale);
    }
    CHECK(d.range == KeptRange::Keep);
    CHECK(d.joinFire);
}

TEST_CASE("unit style: spread takes the enemy the fewest teammates attack, the nearer on a tie, never one far behind") {
    const Candidate c[] = {{1, 100, 1, 2, 1}, {2, 150, 1, 1, 1}, {3, 190, 1, 1, 1}, {4, 900, 1, 0, 1}};
    CHECK(pickSpread(c) == 1);
    Style s; s.target = StyleTarget::Spread;
    CHECK(pickTargetStyled(c, TargetMode::Focus, s) == 1);
    s.target = StyleTarget::Nearest;
    CHECK(pickTargetStyled(c, TargetMode::Focus, s) == 0);
    CHECK(pickSpread({}) == kNoTarget);
}

TEST_CASE("unit style: the file reader takes what it knows and rejects the whole file on anything else") {
    std::istringstream good("FITini\n[Style.a] // note\nst Range = \"short\"\nst Target = \"spread\"\nb JoinFire = FALSE\nf MoraleLoss = 0.5\n"
                            "f Tactic.Joust = 2.5\nb Duel = TRUE\n[Style.b]\nFITend\n");
    const StyleFile f = readStyles(good);
    REQUIRE(f.error.empty());
    REQUIRE(f.styles.size() == 2);
    CHECK(f.styles[0].name == "a"); CHECK(f.styles[0].range == KeptRange::Short); CHECK(f.styles[0].target == StyleTarget::Spread);
    CHECK_FALSE(f.styles[0].joinFire); CHECK(f.styles[0].moraleLoss == 0.5f); CHECK(f.styles[0].tactics[6] == 2.5f); CHECK(f.styles[0].duel);
    CHECK(f.styles[1].range == KeptRange::Keep);
    for (const char* bad : {"[Style.a]\nst Range = \"near\"\n", "[Style.a]\nf Tactic.Dance = 1\n", "[Style.a]\nf MoraleLoss = 9\n",
                            "[Style.a]\n[Style.a]\n", "st Range = \"short\"\n", "[Style.a]\nl Courage = 3\n", "[Styles]\n"}) {
        std::istringstream in(bad);
        const StyleFile r = readStyles(in);
        CHECK(r.styles.empty());
        CHECK_FALSE(r.error.empty());
    }
}

TEST_CASE("unit style: the shipped file reads, and no two shipped styles are the same") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/data/defs/ai/unit_styles.fit");
    REQUIRE(in.good());
    const StyleFile f = readStyles(in);
    CHECK(f.error == "");
    CHECK(f.styles.size() >= 8);
    for (std::size_t i = 0; i < f.styles.size(); ++i)
        for (std::size_t j = i + 1; j < f.styles.size(); ++j) {
            const Style& a = f.styles[i]; const Style& b = f.styles[j];
            bool same = a.range == b.range && a.target == b.target && a.joinFire == b.joinFire && a.moraleLoss == b.moraleLoss && a.duel == b.duel;
            for (int t = 0; same && t < kTacticCount; ++t) same = a.tactics[t] == b.tactics[t];
            CHECK_FALSE(same);
        }
}
