// TERRAIN-AMPLIFY-LAB (GameOS/gameos/terrain_amplify.h): the detail is zero at every original sample and on standable ground, stays inside
// its cap, leaves the input alone when it cannot run, and is deterministic.
#include "doctest.h"
#include "terrain_amplify.h"
#include <cmath>
#include <vector>

namespace {
struct Map {
    int mapSide = 24, V = 0;
    std::vector<float> coarse, fine;
    std::vector<uint8_t> keep;
    Map() {
        V = (mapSide - 1) * 4 + 1;
        coarse.resize(static_cast<size_t>(mapSide) * mapSide);
        for (int y = 0; y < mapSide; ++y) for (int x = 0; x < mapSide; ++x) coarse[static_cast<size_t>(y) * mapSide + x] = 40.0f * x + 8.0f * std::sin(0.7f * y);   // a steep ramp
        fine.resize(static_cast<size_t>(V) * V);
        for (int y = 0; y < V; ++y) for (int x = 0; x < V; ++x) fine[static_cast<size_t>(y) * V + x] = 10.0f * x;
        keep.assign(static_cast<size_t>(V - 1) * (V - 1), 0);
        for (int y = 0; y < V - 1; ++y) for (int x = 0; x < 12; ++x) keep[static_cast<size_t>(y) * (V - 1) + x] = 1;   // the west part is walkable
    }
};
}  // namespace

TEST_CASE("terrain amplify: zero at the original samples and on standable ground, inside the cap") {
    Map m; const auto base = m.fine;
    mc2terrain::amplify::Stats st;
    REQUIRE(mc2terrain::amplify::apply(m.fine, m.V, m.coarse, m.mapSide, m.keep, m.V - 1, -1000.0f, {}, 1.0f, nullptr, &st));
    CHECK(st.active > 0);
    CHECK(st.maxAbsDetail > 1.0f);
    CHECK(st.maxAbsDetail <= 16.0f);
    CHECK(st.maxAbsAtNodes == 0.0f);
    CHECK(st.maxAbsOnKeepOut == 0.0f);
    for (int y = 0; y < m.V; y += 4) for (int x = 0; x < m.V; x += 4) CHECK(m.fine[static_cast<size_t>(y) * m.V + x] == base[static_cast<size_t>(y) * m.V + x]);
}

TEST_CASE("terrain amplify: strength 0, a wrong size or no keep-out leaves the heights alone; the result is deterministic") {
    Map m; const auto base = m.fine;
    CHECK_FALSE(mc2terrain::amplify::apply(m.fine, m.V, m.coarse, m.mapSide, m.keep, m.V - 1, -1000.0f, {}, 0.0f));
    CHECK_FALSE(mc2terrain::amplify::apply(m.fine, m.V, m.coarse, m.mapSide, {}, 0, -1000.0f, {}, 1.0f));
    CHECK(m.fine == base);
    Map a, b;
    mc2terrain::amplify::apply(a.fine, a.V, a.coarse, a.mapSide, a.keep, a.V - 1, -1000.0f, {}, 1.0f);
    mc2terrain::amplify::apply(b.fine, b.V, b.coarse, b.mapSide, b.keep, b.V - 1, -1000.0f, {}, 1.0f);
    CHECK(a.fine == b.fine);
}
