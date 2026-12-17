#include "doctest.h"
#include "terrain_prepass_predicate.inc"

TEST_CASE("terrain prepass visible hidden visible") {
    CHECK(terrainPrepassActive(true, false));
    CHECK_FALSE(terrainPrepassActive(true, true));
    CHECK(terrainPrepassActive(true, false));
    CHECK_FALSE(terrainPrepassActive(false, false));
    CHECK_FALSE(terrainPrepassActive(false, true));
}

TEST_CASE("terrain depth recipe overrides") {
    constexpr int VK_FALSE = 0, VK_COMPARE_OP_EQUAL = 2;
    struct Recipe { bool depthOnly, depthEqual; };
    struct Build {
        struct Attachment { unsigned colorWriteMask = 15; } cba[2];
        int stages[2] = {1, 2};
        struct Depth { int depthWriteEnable = 1, depthCompareOp = 6; } ds;
    };
    auto fill = [](const Recipe& r) {
        Build B;
#include "terrain_depth_overrides.inc"
        return B;
    };
    auto depth = fill({true, false});
    CHECK(depth.cba[0].colorWriteMask == 0);
    CHECK(depth.cba[1].colorWriteMask == 0);
    CHECK(depth.stages[1] == 0);
    CHECK(depth.ds.depthWriteEnable == 1);
    CHECK(depth.ds.depthCompareOp == 6);
    auto equal = fill({false, true});
    CHECK(equal.ds.depthWriteEnable == 0);
    CHECK(equal.ds.depthCompareOp == VK_COMPARE_OP_EQUAL);
    CHECK(equal.cba[0].colorWriteMask == 15);
}
