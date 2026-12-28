#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>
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

// The part of the launch offset (drawn hardpoint minus simulated launch point) still left once the bolt is `flight` along its
// course: the trail starts on the drawn hardpoint and settles onto the simulated course, so no bolt snaps.
inline glm::vec3 launchOffsetRemaining(const glm::vec3& offset, const glm::vec3& flight, const glm::vec3& launch, const glm::vec3& aim)
{
    const float range = glm::length(glm::vec2(aim - launch));
    const float progress = range > 0.001f
        ? std::clamp(glm::length(glm::vec2(flight - launch)) / range, 0.0f, 1.0f) : 1.0f;
    return offset * (1.0f - progress);
}

// A weapon node the shape lacks: the node it is drawn from instead. `has` answers whether the shape holds a node of that
// name. Order: the same name without its trailing number (weapon_lefttorso2 -> weapon_lefttorso), another weapon node on the
// same side, the torso joint. An empty result means the shape has none of them (the caller keeps the unit position).
template <class Has>
inline std::string weaponNodeFallback(const std::string& wanted, const std::vector<std::string>& weaponNodes, Has has)
{
    std::string base = wanted;
    while (!base.empty() && std::isdigit(static_cast<unsigned char>(base.back()))) base.pop_back();
    if (base != wanted && has(base)) return base;
    for (const char* side : {"right", "left", "center"}) {
        if (wanted.find(side) == std::string::npos) continue;
        for (const auto& n : weaponNodes) if (n != wanted && n.find(side) != std::string::npos && has(n)) return n;
    }
    return has("joint_torso") ? "joint_torso" : std::string();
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
