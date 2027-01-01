// Painted plant amounts (GameAdapters/plant_override.h): the file format, its limits and the lookup (offline, header-only).
#include "doctest.h"
#include "GameAdapters/plant_override.h"
#include "GameAdapters/vegetation_clumps.h"

using namespace mc2::plants;

TEST_CASE("plants file: the same override gives the same bytes and reads back") {
    Override o = forMap(12800.0f);
    CHECK(o.side == 200);
    CHECK(encode(o).empty());   // nothing painted: no file
    CHECK(o.paint(Layer::grass, 640.0f, 640.0f, 200.0f, 0));
    CHECK_FALSE(o.paint(Layer::grass, 640.0f, 640.0f, 200.0f, 0));
    o.seed = 123u;
    const std::string text = encode(o);
    std::string reason;
    const auto back = parse(text, reason);
    REQUIRE(back);
    CHECK(encode(*back) == text);
    CHECK(back->seed == 123u);
    CHECK(back->factor(Layer::grass, 640.0f, 640.0f) == 0.0f);
    CHECK(back->factor(Layer::grass, 6417.0f, 6391.0f) == 1.0f);   // unpainted ground is exactly automatic
    CHECK(back->factor(Layer::stones, 640.0f, 640.0f) == 1.0f);    // a layer the file does not name
    CHECK(o.paint(Layer::grass, 640.0f, 640.0f, 400.0f, kAutomatic));
    o.seed.reset();
    CHECK(encode(o).empty());   // painted back to automatic: no file again
}

TEST_CASE("plants file: a broken, cut-off or newer file is refused whole; unknown keys are skipped") {
    std::string reason;
    CHECK(parse("MC2PLANTS 1\ncells 2 64\nfuture key 7\nlayer moss 4x9\nlayer grass 1x0 3x255\nend\n", reason));
    for (const char* bad : {"", "hello", "MC2PLANTS 2\nend\n", "MC2PLANTS 1\ncells 2 64\nlayer grass 4x128\n",
            "MC2PLANTS 1\ncells 2 64\nlayer grass 5x0\nend\n", "MC2PLANTS 1\ncells 2 64\nlayer grass 3x0\nend\n",
            "MC2PLANTS 1\ncells 2 64\nlayer grass 4x256\nend\n", "MC2PLANTS 1\ncells 2000 64\nend\n", "MC2PLANTS 1\nlayer grass 4x0\nend\n"}) {
        reason.clear();
        CHECK_FALSE(parse(bad, reason));
        CHECK_FALSE(reason.empty());
    }
    CHECK_FALSE(parse(std::string(kMaxFileBytes + 1, ' '), reason));
    CHECK(reason == "too_large");
}

TEST_CASE("plants file: grass paint respects clump member type and position") {
    mc2::vegetation::ClumpRecipe recipe;
    const auto clump = mc2::vegetation::makeClump(5, 6, 42, recipe, 0.5f, 0.0f, false);
    int woody = 0, grass = 0;
    for (int i = 0; i < clump.count; ++i) {
        const auto& m = clump.members[static_cast<size_t>(i)];
        const bool bare = mc2::vegetation::clumpMemberPainted(m, 0.0f, 0.0f);
        const bool full = mc2::vegetation::clumpMemberPainted(m, 1.0f, 0.99f);
        CHECK(full);                        // automatic keeps every member
        CHECK(bare == m.woody);             // zero grass: bushes stay, grass goes
        woody += m.woody ? 1 : 0; grass += m.woody ? 0 : 1;
    }
    CHECK(woody > 0);
    CHECK(grass > 0);
    // a painted boundary: each member asks at its own position, not the clump centre's
    Override o = forMap(12800.0f);
    CHECK(o.paint(Layer::grass, 640.0f, 640.0f, 200.0f, 0));
    CHECK(o.factor(Layer::grass, 640.0f, 640.0f) == 0.0f);
    CHECK(o.factor(Layer::grass, 6400.0f, 6400.0f) == 1.0f);
}
