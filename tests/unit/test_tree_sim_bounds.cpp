// Tree gameplay bounds (LOS/contact radius) stay on the stock shape with or without a render override.
#include "doctest.h"
#include "tree_sim_bounds.h"

namespace {
struct Shape { float extentRadius; glm::vec3 minBox, maxBox; };
const Shape kStock{10.0f, {-3, -4, -3}, {3, 12, 3}};
const Shape kStockDmg{6.0f, {-2, -2, -2}, {2, 5, 2}};
const Shape kRender{40.0f, {-12, -4, -12}, {12, 48, 12}};  // a big Remastered crown
}

TEST_CASE("tree sim radius is identical with and without a render override")
{
    using namespace mc2::treebounds;
    // Classic, no override: the instance shape is the stock shape.
    const Shape* classic = gameplayShape(&kStock, &kStock, &kStockDmg, false, false);
    // Remastered or mod override: the instance shape is the render shape, the sim must still see stock.
    const Shape* remastered = gameplayShape(&kRender, &kStock, &kStockDmg, true, false);
    CHECK(classic == remastered);
    CHECK(gameplayRadius(5.0f, remastered->extentRadius) == gameplayRadius(5.0f, classic->extentRadius));
    // The render shape would have raised it (the defect this pins).
    CHECK(gameplayRadius(5.0f, kRender.extentRadius) > gameplayRadius(5.0f, kStock.extentRadius));
}

TEST_CASE("tree sim shape follows the stock damage shape when destroyed")
{
    using namespace mc2::treebounds;
    CHECK(gameplayShape(&kRender, &kStock, &kStockDmg, true, true) == &kStockDmg);
    CHECK(gameplayShape(&kRender, &kStock, static_cast<const Shape*>(nullptr), true, true) == &kStock);
}

TEST_CASE("tree OBB radius is measured on the stock box")
{
    using namespace mc2::treebounds;
    const glm::vec3 pos(100, 200, 5), center(0.5f, 0.25f, -0.5f);
    const float stock = obbRadius(pos, kStock.minBox, kStock.maxBox, center, -1.0f);
    const float render = obbRadius(pos, kRender.minBox, kRender.maxBox, center, -1.0f);
    CHECK(render > stock);
    // Same inputs, same answer, and an earlier larger value is kept.
    CHECK(obbRadius(pos, kStock.minBox, kStock.maxBox, center, -1.0f) == stock);
    CHECK(obbRadius(pos, kStock.minBox, kStock.maxBox, center, 1e6f) == 1e6f);
    // Corner formula: (x, z, y) swap, nodeCenter added.
    const glm::vec3 c(pos.x + 3 + 0.5f, pos.y + 3 - 0.5f, pos.z + 12 + 0.25f);
    CHECK(obbRadius(pos, kStock.minBox, kStock.maxBox, center, -1.0f) >= glm::length(c) - 1e-3f);
}

TEST_CASE("tree bounds/the stock pin does not depend on the chain kind or RestoredLeaves") {
    using namespace mc2::treebounds;
    CHECK(stockPinnedRadius(3.0f, 8.0f, true) == 8.0f);
    CHECK(stockPinnedRadius(9.0f, 8.0f, true) == 9.0f);
    CHECK(stockPinnedRadius(3.0f, 8.0f, false) == 3.0f);
}

TEST_CASE("tree bounds/the pin decision is the same with RestoredLeaves on and off") {
    using namespace mc2::treebounds;
    // Inputs: eligible, off-path chain installed (switch off), Tree Maker probe imports (switch on); the Tree Maker outcome is the same fact.
    for (bool eligible : {false, true})
        for (bool treeMaker : {false, true}) {
            const bool off = stockPinDecision(false, eligible, treeMaker, false);
            const bool on = stockPinDecision(true, eligible, false, treeMaker);   // the snag or canopy chain installed: no Tree Maker chain
            CHECK(on == off);
            CHECK(off == (eligible && treeMaker));
        }
    // Snag failure or canopy chain with the pack present pins; no pack or a mod override does not.
    CHECK(stockPinnedRadius(3.0f, 8.0f, stockPinDecision(true, true, false, true)) == 8.0f);
    CHECK(stockPinnedRadius(3.0f, 8.0f, stockPinDecision(true, true, true, false)) == 3.0f);
    CHECK(stockPinnedRadius(3.0f, 8.0f, stockPinDecision(true, false, false, true)) == 3.0f);
}
