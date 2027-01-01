#include "RenderCore/PropListRoute.h"
#include "doctest.h"
#include <vector>

TEST_CASE("prop_list_route: opaque packets split by double-sidedness, alpha packets go to core") {
    using namespace PropList;
    // A tree type: opaque double-sided trunk first, then the alpha leaf packet, then an opaque packet after it.
    auto trunk = routeCore(true, 0, true);
    CHECK(trunk.list == kOpaqueDoubleSided);
    CHECK(trunk.opaquePrefix);
    auto leaf = routeCore(trunk.opaquePrefix, 1, true);
    CHECK(leaf.list == kCore + kDouble);
    CHECK(leaf.alphaTestable);
    auto after = routeCore(leaf.opaquePrefix, 0, false);   // a later coplanar packet keeps its order behind the leaf
    CHECK(after.list == kCore);
    CHECK_FALSE(after.alphaTestable);
    // A building: single-sided opaque packets take the culling opaque list.
    CHECK(routeCore(true, 0, false).list == kOpaque);
    CHECK(routeCore(true, 2, false).list == kCore);   // alphaTest == 2 (late class) is alpha-tested too
}

TEST_CASE("prop_list_route: a single-sided opaque packet after a double-sided one keeps draw order") {
    using namespace PropList;
    auto ss = routeCore(true, 0, false);
    CHECK(ss.list == kOpaque);
    auto ds = routeCore(ss.opaquePrefix, 0, true, ss.doubleSidedSeen);
    CHECK(ds.list == kOpaqueDoubleSided);   // kOpaque -> kOpaqueDoubleSided is already in draw order
    CHECK(ds.doubleSidedSeen);
    auto ds2 = routeCore(ds.opaquePrefix, 0, true, ds.doubleSidedSeen);
    CHECK(ds2.list == kOpaqueDoubleSided);
    auto late = routeCore(ds2.opaquePrefix, 0, false, ds2.doubleSidedSeen);
    CHECK(late.list == kCore);   // kOpaque draws before kOpaqueDoubleSided, so it would lose the GEQUAL tie
    CHECK_FALSE(late.opaquePrefix);
}

TEST_CASE("prop_list_route: only alpha-tested packets of tier 0 get a fringe or late row") {
    using namespace PropList;
    CHECK(routeFringe(0, true, false) == kNoList);   // opaque trunk of an alpha-ON type: no fringe, no late
    CHECK(routeFringe(1, false, false) == kFringe);
    CHECK(routeFringe(1, true, false) == kFringe + kDouble);
    CHECK(routeFringe(2, false, false) == kLate);
    CHECK(routeFringe(1, false, true) == kNoList);   // tier >= 1 takes the hard cutout only
    CHECK(routeFringe(2, false, true) == kNoList);
    CHECK_FALSE(tierSkipsFringe(0));
    CHECK(tierSkipsFringe(1));
}

TEST_CASE("prop_list_route: a crown without a window drops its fringe and late rows") {
    using namespace PropList;
    CHECK(crownDropsFringe(true, 1.0f, false));
    CHECK(crownDropsFringe(true, -4097.0f, false));    // the turned form is a tree too
    CHECK_FALSE(crownDropsFringe(true, -4096.0f, false));   // exactly -4096 is no crown
    CHECK_FALSE(crownDropsFringe(true, 0.0f, false));
    CHECK_FALSE(crownDropsFringe(false, 1.0f, false));   // no table on the card: the shader sees no crown
    CHECK_FALSE(crownDropsFringe(true, 1.0f, true));     // a window is no tree
    // A type outside the table, or one whose entry is cut short, has no crown.
    std::vector<float> hot(12u * 2u, 0.0f);
    hot[12u * 1u + 7u] = 2.0f;
    CHECK(canopyYOfType(hot, 1) == 2.0f);
    CHECK(canopyYOfType(hot, 2) == 0.0f);
    CHECK(canopyYOfType(std::span<const float>(hot.data(), 12u * 1u + 11u), 1) == 0.0f);
    struct Inst { uint32_t flags; };
    const Inst plain[2] = {{0}, {1}}, windowed[2] = {{0}, {2}};
    CHECK(runDropsFringe<Inst>(true, hot, 1, plain));
    CHECK_FALSE(runDropsFringe<Inst>(true, hot, 1, windowed));
    CHECK_FALSE(runDropsFringe<Inst>(true, hot, 0, plain));
    CHECK_FALSE(runDropsFringe<Inst>(true, hot, 2, plain));
}
