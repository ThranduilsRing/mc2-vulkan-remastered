#pragma once
#include "../mclib/math/glm_config.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace mc2 {
struct TreeVariation {
    glm::mat4 local{1.f};
    std::array<float,3> tint{1.f,1.f,1.f};
};

// Rebuild the same visual pose on static registration and immediate submit.
// Position is stable across LODs and requires no simulation random draws. Only the map place counts: a standing tree sits on the lowest
// ground under its root and a falling one on the ground at its centre, and both must look the same.
// scale: a model that stands in for another tree kind is drawn at that kind's height.
inline TreeVariation treeVariation(glm::vec3 origin, float scale = 1.f) {
    uint32_t seed = 0;
    for (int axis : {0, 2})
        seed = (seed ^ std::bit_cast<uint32_t>(origin[axis])) * 16777619u;
    auto sample = [&seed]() {
        seed ^= seed >> 16; seed *= 0x7feb352du;
        seed ^= seed >> 15; seed *= 0x846ca68bu; seed ^= seed >> 16;
        return static_cast<float>(seed & 65535u) / 65535.0f;
    };
    const float angle = sample() * 6.283185307f;
    const float width = scale * (0.9f + 0.2f * sample()), height = scale * (0.9f + 0.2f * sample());
    const float depth = scale * (0.9f + 0.2f * sample());
    TreeVariation out;
    out.local[0][0] = std::cos(angle)*width; out.local[0][2] = std::sin(angle)*depth;
    out.local[2][0] = -std::sin(angle)*width; out.local[2][2] = std::cos(angle)*depth;
    out.local[1][1] = height;
    const float value = 0.94f + 0.12f * sample(), hue = (sample()-0.5f)*0.03f;
    out.tint = {value*(1.0f+hue), value, value*(1.0f-hue)};
    return out;
}
}
