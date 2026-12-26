#pragma once
#include "math/glm_config.h"
#include "../sim_tick_clock.h"

namespace mc2::net {
// The camera seen by match scripts starts at the authored pose. Only ABL
// commands and simulation ticks move it. Rendering, terrain clamps, mouse
// movement and the player's choice of lens belong to the local camera.
template<typename T>
struct ScriptMotion {
    T value{}, goal{};
    float remaining = 0;

    void set(T next) { value = goal = next; remaining = 0; }
    void moveTo(T next, float seconds) {
        goal = next;
        remaining = seconds;
        if (!(seconds > 0)) set(next);
    }
    void tick() {
        if (!(remaining > 0)) return;
        if (remaining <= sim::kTickSecondsF) { set(goal); return; }
        value += (goal - value) * (sim::kTickSecondsF / remaining);
        remaining -= sim::kTickSecondsF;
    }
};

struct ScriptCamera {
    ScriptMotion<glm::vec3> position, rotation, velocity;
    ScriptMotion<float> zoom;
    long target = -1;

    void tick() {
        velocity.tick();
        const auto& v = velocity.value;
        // Same velocity gate as Camera::update.
        if (position.remaining <= 0 && v.x != 0 && v.y != 0 && v.z != 0)
            position.set(position.value + v * sim::kTickSecondsF);
        position.tick();
        rotation.tick();
        zoom.tick();
    }
};
inline ScriptCamera scriptCamera;
} // namespace mc2::net
