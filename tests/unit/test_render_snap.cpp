// tests/unit/test_render_snap.cpp
// UNIT-VISUAL-SNAP-2: the render-only delta lifts effect anchors and the selection box, and only the copy passed in.
#include "doctest.h"
#include "render_snap.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>

namespace {

std::string readRepoFile(const char* relPath) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + relPath, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), "cannot open " << relPath);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// A mover ticked at 30 Hz and presented at `fps`, moving `speed` px/s. The tick's push re-poses it at the tick
// position, the pose blends it, the bounds read `position`. Worst deviation of the selection rect from the drawn
// mover, in px beyond the continuous per-frame step. `boundsFirst` bounds after the push and before the blend.
double worstRectDeviation(double fps, double speed, bool boundsFirst) {
    const double tick = 1.0 / 30.0;
    double bank = 0.0, from = 0.0, to = 0.0, position = 0.0, drawn = 0.0, rect = 0.0, worst = 0.0;
    const auto push = [&](bool ticked) { if (ticked) position = to; };
    const auto pose = [&] { position = from + (to - from) * (bank / tick); drawn = position; };
    const auto bounds = [&] { rect = position; };
    for (double t = 0.0; t < 3.0; t += 1.0 / fps) {
        bank += 1.0 / fps;
        const bool ticked = bank >= tick;
        if (ticked) { bank -= tick; from = to; to += speed * tick; }
        const double previous = rect;
        if (boundsFirst) { push(ticked); bounds(); pose(); } else { push(ticked); pose(); bounds(); }
        worst = std::max({worst, std::abs(rect - drawn), std::abs(rect - previous) - speed / fps});
    }
    return worst;
}
}

TEST_CASE("render snap: mover presentation applies the blended pose before recalcBounds")
{
    const std::string source = readRepoFile("code/objmgr_misc.cpp");
    for (const char* loop : {"GameLogic.Presentation.Mechs", "GameLogic.Presentation.Vehicles"}) {
        const auto start = source.find(loop);
        REQUIRE(start != std::string::npos);
        const auto pose = source.find("setObjectParameters(", start);
        const auto bounds = source.find("recalcBounds()", start);
        REQUIRE(pose != std::string::npos);
        REQUIRE(bounds != std::string::npos);
        CHECK(pose < bounds);
    }
}

TEST_CASE("render snap: a rect bounded from the presented pose tracks it within 1 px across ticks")
{
    for (double fps : {165.0, 90.0, 60.0, 45.0})
        CHECK(worstRectDeviation(fps, 90.0, false) <= 1.0);
    CHECK(worstRectDeviation(165.0, 90.0, true) > 1.0);
}

TEST_CASE("render snap: effect anchor lifts on mc2 z only and the input is untouched")
{
    const glm::vec3 sim(10.0f, 20.0f, 30.0f);
    const glm::vec3 anchor = mc2snap::liftAnchorZ(sim, 12.5f);
    CHECK(anchor.x == sim.x);
    CHECK(anchor.y == sim.y);
    CHECK(anchor.z == doctest::Approx(42.5f));
    CHECK(sim == glm::vec3(10.0f, 20.0f, 30.0f));
}

TEST_CASE("render snap: zero delta (gate off or no bake) is an exact no-op")
{
    CHECK(mc2snap::liftAnchorZ(glm::vec3(1.0f, 2.0f, 3.0f), 0.0f) == glm::vec3(1.0f, 2.0f, 3.0f));
}

TEST_CASE("render snap: selection box lifts all 8 corners on mc2 z only")
{
    glm::vec3 box[8];
    for (int i = 0; i < 8; ++i) box[i] = glm::vec3(float(i), float(-i), 100.0f);
    mc2snap::liftBoxZ(box, -9.0f);
    for (int i = 0; i < 8; ++i) {
        CHECK(box[i].x == float(i));
        CHECK(box[i].y == float(-i));
        CHECK(box[i].z == doctest::Approx(91.0f));
    }
}

TEST_CASE("render snap: node unlift is the inverse of the anchor lift and keeps the not-found zero vector")
{
    const glm::vec3 p(10.0f, 20.0f, 30.0f);
    CHECK(mc2snap::unliftNodeZ(mc2snap::liftAnchorZ(p, 0.5f), 0.5f) == p);
    CHECK(mc2snap::unliftNodeZ(glm::vec3(0.0f), 0.5f) == glm::vec3(0.0f));
    CHECK(mc2snap::unliftNodeZ(p, 0.0f) == p);
}
