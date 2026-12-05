#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace toy_scene {
// Orbit camera in MC2 world space (x east, y north, z elevation), the space the game's terrain, props and mechs live in.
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
        return {{{target[0] + radius * cp * sy, target[1] + radius * cp * cy, target[2] + radius * sp}},
                {{cy, -sy, 0.0f}}, {{-sp * sy, -sp * cy, cp}}};
    }
};

// Named views for one-command captures. Low angles are first-class: the game camera is 360 degrees of azimuth, 10-90 of elevation.
struct Bookmark { const char* name; float yawDegrees, elevationDegrees, distance; };
inline constexpr Bookmark kBookmarks[] = {
    {"low", 35.0f, 12.0f, 150.0f},
    {"cinematic", -50.0f, 7.0f, 110.0f},
    {"mid", 20.0f, 30.0f, 200.0f},
    {"high", 25.0f, 58.0f, 260.0f},
};

inline const Bookmark* findBookmark(std::string_view name) {
    for (const auto& bookmark : kBookmarks) if (name == bookmark.name) return &bookmark;
    return nullptr;
}

// A bookmark name, or "yaw,elevation,distance" in degrees and world units.
inline bool parseCameraSpec(std::string_view spec, OrbitCamera& camera) {
    constexpr float radians = 0.01745329252f;
    if (const auto* bookmark = findBookmark(spec)) {
        camera.yaw = bookmark->yawDegrees * radians;
        camera.elevation = bookmark->elevationDegrees;
        camera.distance = bookmark->distance;
        return true;
    }
    float v[3]{};
    const std::string text(spec);
    if (std::sscanf(text.c_str(), "%f,%f,%f", v, v + 1, v + 2) != 3 || !(v[2] > 0.0f)) return false;
    camera.yaw = v[0] * radians;
    camera.elevation = v[1];
    camera.distance = v[2];
    return true;
}

// Lighting presets are the inputs a mission's camera publishes: sun pitch/yaw in degrees, sun and ambient bytes, night state.
struct LightPreset {
    const char* name;
    float pitch, yaw;
    unsigned char sun[3], ambient[3];
    bool night;
    float nightFactor;
};
inline constexpr LightPreset kPresets[] = {
    {"day", 52.0f, 35.0f, {255, 244, 224}, {62, 70, 86}, false, 0.0f},
    {"dusk", 27.0f, 120.0f, {255, 170, 110}, {40, 44, 66}, false, 0.0f},
    {"night", 40.0f, 200.0f, {34, 44, 84}, {14, 18, 34}, true, 1.0f},
};

inline const LightPreset* findPreset(std::string_view name) {
    for (const auto& preset : kPresets) if (name == preset.name) return &preset;
    return nullptr;
}
} // namespace toy_scene
