#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace toy_scene {
enum class Phase { Terrain, Mech, Prop, Water };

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

struct SceneView {
    OrbitCamera::View camera;
    std::array<float, 3> sunDirection;
};

// No Mission, ObjectManager, team, objective, tick, or game-camera ownership.
class ToySceneHost {
public:
    virtual ~ToySceneHost() = default;
    virtual bool load(Phase phase) = 0;
    virtual void draw(const SceneView& view) = 0;
    virtual const char* reloadShaders() = 0;
};

class StubToySceneHost final : public ToySceneHost {
public:
    // TODO(big62-standalone-a P1 scene host): load/register/finalize/light
    // stock terrain, then one TGL mech, one prop, and water; never load a Mission.
    bool load(Phase) override { return false; }
    // TODO(big62-modules P1.3): bind production draw submission without GameOS host globals.
    void draw(const SceneView&) override {}
    // TODO(big62-standalone-a P0 tuning correctness): validate every variant's
    // reflection contract before a frame-boundary swap; retain last good shaders.
    const char* reloadShaders() override { return "Stub: no scene shaders loaded; nothing reloaded"; }
};
} // namespace toy_scene
