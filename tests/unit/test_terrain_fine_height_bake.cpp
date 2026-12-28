// The terrain-owned filtered height field the fine-normal fetch reads: one baked cell per fragment tap, exactly
// cliffVisualHeight at interior, border (p = -1 and p = side) and cliff cells.
#include "doctest.h"
#include "gameos/terrain_fine_height_bake.h"

#include <cstdint>
#include <vector>

TEST_CASE("terrain fine height bake equals per-tap cliffVisualHeight on the apron, border and cliff cells") {
    const int V = 37;
    std::vector<float> raw(static_cast<size_t>(V) * V);
    uint32_t s = 12345u;
    const auto rnd = [&s] { s = s * 1664525u + 1013904223u; return static_cast<float>(s >> 8) / 16777216.0f; };
    for (int y = 0; y < V; ++y)
        for (int x = 0; x < V; ++x)
            raw[static_cast<size_t>(y) * V + x] = 10.0f * rnd() + ((x / 6 + y / 5) % 3 == 0 ? 90.0f : 0.0f); // plateaus: rise > 24 across their edges
    std::vector<float> baked(terrain_fine_height::apronCount(V));
    terrain_fine_height::bake(raw.data(), V, baked.data());
    const auto tap = [&](int x, int y) { return raw[static_cast<size_t>(std::clamp(y, 0, V - 1)) * V + std::clamp(x, 0, V - 1)]; };
    int cliff = 0, border = 0;
    for (int y = -1; y <= V; ++y)
        for (int x = -1; x <= V; ++x) {
            const float expect = terrain_fine_height::cliffVisualHeight(tap, x, y);
            REQUIRE(baked[static_cast<size_t>(y + 1) * (V + 2) + (x + 1)] == expect);
            cliff += expect != tap(x, y);
            border += (x < 0 || y < 0 || x >= V || y >= V);
        }
    CHECK(cliff > 50);               // the filtered branch was exercised
    CHECK(border == 4 * V + 4);      // p = -1 and p = side rings
}

TEST_CASE("terrain fine height apron covers every vertex read; any other grid width is refused") {
    for (int mapSide : {2, 3, 65, 129, 193, 257, 385, 513}) {
        const int V = (mapSide - 1) * 4 + 1;
        CHECK(terrain_fine_height::vertexReadsInsideApron(mapSide, V));
        CHECK_FALSE(terrain_fine_height::vertexReadsInsideApron(mapSide, V - 1));
        CHECK_FALSE(terrain_fine_height::vertexReadsInsideApron(mapSide, V + 1));
    }
    CHECK_FALSE(terrain_fine_height::vertexReadsInsideApron(1, 1));
}

TEST_CASE("terrain fine gradients equal filtered central differences after edits and map replacement") {
    for (const int side : {37, 6}) {
        std::vector<float> raw(static_cast<size_t>(side) * side, 20.0f);
        std::vector<float> filtered(terrain_fine_height::apronCount(side));
        std::vector<float> gradients(2 * raw.size());
        for (int revision = 0; revision < 3; ++revision) {
            if (revision == 1) raw[side - 1] += 75.0f;
            if (revision == 2) raw[side / 2 * side + side / 2] -= 60.0f;
            terrain_fine_height::bake(raw.data(), side, filtered.data());
            terrain_fine_height::bakeGradients(filtered.data(), side, gradients.data());
            const auto h = [&](int x, int y) { return filtered[(y + 1) * (side + 2) + x + 1]; };
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    const int word = 2 * (y * side + x);
                    REQUIRE(gradients[word] == -(h(x + 1, y) - h(x - 1, y)) / 64.0f);
                    REQUIRE(gradients[word + 1] == (h(x, y + 1) - h(x, y - 1)) / 64.0f);
                }
            }
        }
    }
}
