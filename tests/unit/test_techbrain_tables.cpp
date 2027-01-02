// Trigger: code/techbrain_tables.h (unit AI tables: built-in values, the data file reader, the digest).
#include "doctest.h"

#include "techbrain_tables.h"
#include <fstream>
#include <sstream>
#include <string>

using namespace mc2::techbrain;

namespace {
bool read(const std::string& text, Tables& out, std::string& error) {
    std::istringstream in(text);
    return readTables(in, out, error);
}
}

TEST_CASE("unit tables: the shipped file reads and equals the built-in tables") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/data/defs/ai/unit_ai_tables.fit");
    REQUIRE(in.good());
    Tables t;
    std::string error;
    REQUIRE(readTables(in, t, error));
    CHECK(error == "");
    CHECK(digest(t) == digest(builtIn()));
}

TEST_CASE("unit tables: an empty file is the built-in tables, and the digest is FNV-1a over fixed-width bytes") {
    Tables t;
    std::string error;
    CHECK(read("", t, error));
    CHECK(digest(t) == digest(builtIn()));
    CHECK(read("FITini\nFITend\n", t, error));
    CHECK(digest(t) == digest(builtIn()));
    const std::uint8_t a = 'a';
    CHECK(fnv1a(kFnvBasis, &a, 1) == 0xaf63dc4c8601ec8cull);   // the published FNV-1a 64 vector for "a"
    Tables zero = builtIn(), negZero = builtIn();
    zero.choose.level[0].weights[0] = 0.0f;
    negZero.choose.level[0].weights[0] = -0.0f;
    CHECK(digest(zero) == digest(negZero));
}

TEST_CASE("unit tables: one key changed in each kind of block changes only that field") {
    struct Row { const char* text; void (*edit)(Tables&); };
    const Row rows[] = {
        {"[Sense]\nf Cluster = 650\n", [](Tables& t) { t.sense.cluster = 650.0f; }},
        {"[Sense]\nl Candidates = 5\n", [](Tables& t) { t.sense.candidates = 5; }},
        {"[Judge]\nf MateLoss = 0.1\n", [](Tables& t) { t.judge.mateLoss = 0.1f; }},
        {"[Choose]\nf WeakerBy = 0.2\n", [](Tables& t) { t.choose.weakerBy = 0.2f; }},
        {"[Level.2]\nf ThinkSec = 0.4\n", [](Tables& t) { t.choose.level[2].thinkSec = 0.4f; }},
        {"[Level.3]\nf Tactic.Joust = 0.5\n", [](Tables& t) { t.choose.level[3].weights[6] = 0.5f; }},
        {"[Level.1]\nst Target = \"threat\"\n", [](Tables& t) { t.choose.level[1].target = TargetMode::Threat; }},
        {"[Kind.Air]\nb Attacks = FALSE\n", [](Tables& t) { t.choose.kind[3].attacks = false; }},
        {"[Kind.Air]\nf Mask.HitAndRun = 1\n", [](Tables& t) { t.choose.kind[3].tacticMask[11] = 1.0f; }},
        {"[Act]\nf RoutDistance = 400\n", [](Tables& t) { t.act.routDistance = 400.0f; }},
    };
    for (const Row& r : rows) {
        Tables t;
        std::string error;
        REQUIRE_MESSAGE(read(r.text, t, error), error);
        Tables expected = builtIn();
        r.edit(expected);
        CHECK(digest(t) == digest(expected));
        CHECK(digest(t) != digest(builtIn()));
    }
}

TEST_CASE("unit tables: a bad file is refused whole, names its line and leaves the tables alone") {
    const char* bad[] = {
        "[Sense]\nf Cluster = 600\n[Nothing]\n",
        "[Sense]\nf Clusters = 600\n",
        "[Sense]\nf Cluster = 99999\n",
        "[Sense]\n[Act]\n[Sense]\n",
        "[Sense]\nf Cluster = near\n",
        "[Level.4]\n",
        "[Sense]\nf Cluster = nan\n",
        "[Sense]\nf Cluster = 600\nf Cluster = 601\n",
        "[Sense]\nl Cluster = 600\n",
    };
    for (const char* text : bad) {
        Tables t = builtIn();
        t.act.routDistance = 123.0f;
        const std::uint64_t before = digest(t);
        std::string error;
        CHECK_FALSE(read(text, t, error));
        CHECK(error.rfind("line ", 0) == 0);
        CHECK(digest(t) == before);
    }
    Tables t;
    std::string error;
    CHECK_FALSE(read("[Sense]\nf Cluster = 600\n[Level.4]\n", t, error));
    CHECK(error.rfind("line 3", 0) == 0);
}

TEST_CASE("unit tables: the built-in tables hold the layer's own values and thresholds") {
    const Tables t = builtIn();
    for (int i : {0, 2}) {
        CHECK(t.choose.level[i].reactionSec == kLevels[i].reactionSec);
        CHECK(t.choose.level[i].target == kLevels[i].target);
        CHECK(t.choose.level[i].thinkSec == kLevels[i].thinkSec);
        CHECK(t.choose.level[i].moraleScale == kLevels[i].moraleScale);
        for (int k = 0; k < kTacticCount; ++k) CHECK(t.choose.level[i].weights[k] == kLevels[i].weights[k]);
        CHECK(t.choose.kind[i].attacks == kKinds[i].attacks);
        CHECK(t.choose.kind[i].reactionScale == kKinds[i].reactionScale);
        for (int k = 0; k < kTacticCount; ++k) CHECK(t.choose.kind[i].tacticMask[k] == kKinds[i].tacticMask[k]);
    }
    CHECK(t.sense.supportAlarm == kSupportAlarm);
    CHECK(t.sense.noteAge == FocusBoard::kMaxAge);
    for (MoraleState s : {MoraleState::Steady, MoraleState::Shaken, MoraleState::Retreating, MoraleState::Routed})
        for (float v : {0.54f, 0.56f, 0.34f, 0.36f, 0.14f, 0.16f, 0.24f, 0.26f, 0.49f, 0.51f, 0.64f, 0.66f})
            CHECK(nextState(t.judge, s, v) == nextState(s, v));
}
