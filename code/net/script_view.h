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

// Match the scroll, half-second flashes and final completion update in
// MissionInterfaceManager. Frame rate and the presence of a local widget
// must not decide whether ABL can start another callout.
struct ScriptCallout {
    bool running = false;
    float scroll = 0, flashTime = 0;
    long flashes = 0;

    bool start(float seconds, long count, bool iconsOnly) {
        if (running) return false;
        running = !iconsOnly;
        scroll = seconds;
        flashes = count;
        flashTime = 0;
        return true;
    }
    void tick() {
        if (!running) return;
        if (scroll > 0) scroll -= sim::kTickSecondsF;
        else if (flashes > 0) {
            flashTime += sim::kTickSecondsF;
            if (flashTime > 0.5f) { flashTime = 0; --flashes; }
        } else running = false;
    }
};
inline ScriptCallout scriptCallout;

// What a script function may answer from this PC alone (its campaign save, a local file, a memory address): in a match never
// the local value, because the other PC has another one and the script would take another branch there. Every such function
// answers through this, so the rule has one place and one test.
template<typename T>
constexpr T matchAnswer(bool inMatch, T local, T stock) { return inMatch ? stock : local; }
} // namespace mc2::net
