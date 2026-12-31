#pragma once
// Undergrowth of the new trees: small copies of a tree's own model, drawn beside it. A sapling stands on its trunk; a bush is a crown
// sunk to the ground. Render only: no game object, no cell of the movement map, nothing in a save.
#include "math/glm_config.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace mc2::undergrowth {
struct Plant {
    glm::vec2 offset;     // map units from the parent's trunk
    float scale, yaw, sink; // sink: share of the plant's height below the ground
    float tint[3];
    float wide[2], high;    // stretch across and upward, on top of scale
    float lean[2];          // sideways shift of the top, share of the height
    float source;           // 0 to 1: which of the map's tree models of the same sort it is made of
};
inline constexpr int kMost = 5;             // per tree
// Per map. The leaf pass draws at most 16384 rows a frame, three per tree or plant in view; plants a few pixels high are left out before it.
inline constexpr unsigned kBudget = 4500;

// The same plants for the same place, on every load. share: 0 to 1, lowered on maps with very many trees.
inline int plantsOf(glm::vec2 tree, bool conifer, float share, Plant (&out)[kMost]) {
    uint32_t seed = 2166136261u;
    for (const float v : {tree.x, tree.y}) seed = (seed ^ std::bit_cast<uint32_t>(v)) * 16777619u;
    const auto next = [&seed] {
        seed += 0x9e3779b9u;
        uint32_t h = seed;
        h = (h ^ (h >> 16)) * 0x7feb352du;
        h = (h ^ (h >> 15)) * 0x846ca68bu;
        return static_cast<float>((h ^ (h >> 16)) & 0xffffffu) / 16777216.0f;
    };
    // Undergrowth comes in thickets: some 50 m of forest have much of it, the next have little.
    const auto thicket = [](float x, float y) {
        const float s = std::sin(std::floor(x) * 127.1f + std::floor(y) * 311.7f) * 43758.547f;
        return s - std::floor(s);
    };
    share *= 0.25f + 1.6f * thicket(tree.x / 250.0f, tree.y / 250.0f);
    int n = 0;
    for (int k = 0; k < kMost; ++k) {
        const float keep = next(), turn = next() * 6.2831853f, away = next(), size = next(), kind = next(), hue = next(), light = next();
        Plant p{};
        p.yaw = next() * 6.2831853f;
        // Two close by in the undergrowth, one at the edge, two strays out in the open.
        const float reach = k < 2 ? 18.0f + 34.0f * away : k == 2 ? 50.0f + 50.0f * away : 100.0f + 500.0f * away * away;
        if (keep >= share * (k < 2 ? 0.55f : k == 2 ? 0.45f : 0.50f)) continue;
        p.offset = reach * glm::vec2(std::cos(turn), std::sin(turn));
        const bool bush = kind < (conifer ? 0.25f : 0.70f);
        p.scale = bush ? 0.11f + 0.21f * size * size : conifer ? 0.10f + 0.24f * size * size : 0.12f + 0.20f * size * size;
        p.sink = bush ? conifer ? 0.12f : 0.34f : 0.01f;
        const float value = 0.78f + 0.24f * light, warm = (hue - 0.65f) * 0.20f;   // from fresh green to olive and brownish
        p.tint[0] = value * (1.0f + warm); p.tint[1] = value; p.tint[2] = value * (1.0f - 0.8f * warm);
        // No two alike: low and broad, slim and upright, some leaning. The leaf pass varies leaf size and gaps (canopy_geometry.slang).
        const float form = next(), broad = bush ? 0.85f + 0.75f * form : 0.80f + 0.35f * form;
        p.wide[0] = broad * (0.88f + 0.24f * next()); p.wide[1] = broad * (0.88f + 0.24f * next());
        p.high = std::min(bush ? 1.20f - 0.50f * form : 1.25f - 0.35f * form, 0.38f / p.scale);   // under 0.4 it counts as a small plant
        const float slant = (bush ? 0.30f : conifer ? 0.05f : 0.16f) * next(), side = next() * 6.2831853f;
        p.lean[0] = slant * std::cos(side); p.lean[1] = slant * std::sin(side);
        p.source = next();
        out[n++] = p;
    }
    return n;
}
}
