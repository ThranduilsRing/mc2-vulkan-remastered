#pragma once
#include <algorithm>
#include <cmath>
#include "../mclib/math/glm_config.h"

// Correct the locked simulation trajectory toward the live visual target.
// Flight lifetime and damage remain owned by WeaponBolt::update.
inline glm::vec3 missilePresentationPosition(glm::vec3 flight, const glm::vec3& launch,
    const glm::vec3& aim, const glm::vec3& liveTarget)
{
    const float range = glm::length(glm::vec2(aim - launch));
    const float progress = range > 0.001f
        ? std::clamp(glm::length(glm::vec2(flight - launch)) / range, 0.0f, 1.0f) : 1.0f;
    flight += (liveTarget - aim) * progress;
    return flight;
}

// Muzzle FX frame for one presentation frame. WHY: a bolt stops refreshing its own position once gameplay retires
// it (an MG bolt one tick after the hit), but its muzzle flash plays on; it must stay on the owner's live hardpoint.
// yawDeg is the firing heading in GameObject::getRotation's convention (forward = (sin r, -cos r)).
struct MuzzlePresentationFrame { glm::vec3 at; float yawDeg; };
inline MuzzlePresentationFrame muzzlePresentationFrame(const glm::vec3* liveHardpoint, const glm::vec3& spawnAt,
    const glm::vec3& aim, float fallbackYawDeg)
{
    const glm::vec3 at = liveHardpoint ? *liveHardpoint : spawnAt;
    const glm::vec2 toAim(aim.x - at.x, aim.y - at.y);
    if (glm::dot(toAim, toAim) < 1e-6f) return {at, fallbackYawDeg};
    return {at, glm::degrees(std::atan2(toAim.x, -toAim.y))};
}
