#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace toy_scene {
struct OrbitCamera {
    float yaw = 0.6f, elevation = 10.0f, distance = 100.0f;
    std::array<float, 3> target{};
    struct View { std::array<float, 3> eye, right, up; };
    View view() const {
        constexpr float radians = 0.01745329252f;
        const float pitch = std::clamp(elevation, 1.0f, 90.0f) * radians;
        const float sy = std::sin(yaw), cy = std::cos(yaw);
        const float sp = std::sin(pitch), cp = std::cos(pitch);
        const float radius = std::max(distance, 0.1f);
        return {{{target[0] + radius * cp * sy, target[1] + radius * sp,
                  target[2] + radius * cp * cy}},
                {{cy, 0.0f, -sy}}, {{-sp * sy, cp, -sp * cy}}};
    }
};

} // namespace toy_scene
