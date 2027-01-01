#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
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

// A weapon mount place is usable for drawing when the shape has a node there above the knees (y >= 8) and not behind the back
// plate (z <= 2). Positions are the node's rest pivot in the mech's own frame: x to the mech's right, y up above the ground
// between the feet, z back (forward is -z).
inline bool weaponNodePlaceUsable(const glm::vec3& p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)
        && (p.x != 0.0f || p.y != 0.0f || p.z != 0.0f) && p.y >= 8.0f && p.z <= 2.0f;
}

inline std::string weaponNodeLower(const std::string& name)
{
    std::string s = name;
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// side: 0 right, 1 left, 2 center, -1 unknown. Handles the long words and the short weapon_r... / weapon_l... / weapon_c... form.
inline int weaponNodeSide(const std::string& name)
{
    const std::string s = weaponNodeLower(name);
    if (s.find("center") != std::string::npos || s.find("centre") != std::string::npos
        || s.rfind("weapon_c", 0) == 0 || s.rfind("wc_", 0) == 0) return 2;
    if (s.find("right") != std::string::npos || s.rfind("weapon_r", 0) == 0) return 0;
    if (s.find("left") != std::string::npos || s.rfind("weapon_l", 0) == 0) return 1;
    return -1;
}

// part: 0 torso, 1 arm, 2 other.
inline int weaponNodePart(const std::string& name)
{
    const std::string s = weaponNodeLower(name);
    if (s.find("torso") != std::string::npos || s.find("chest") != std::string::npos || s.find("spine") != std::string::npos) return 0;
    if (s.find("arm") != std::string::npos || s.find("shoulder") != std::string::npos) return 1;
    return 2;
}

// The shape node a weapon is drawn from. `wanted` is the authored mount, `weaponNodes` the mech's declared weapon mounts in
// table order, `shapeNodes` every node name of the shape, and `has`/`position` say whether a name is in the shape and its rest
// pivot. A usable wanted node is kept. A node the shape lacks, or one below the knees or behind the back plate, is replaced by
// a usable weapon mount of the same side and body part (short names may be weapon mounts not in the declared list); ties rotate
// through `slot` so weapons without their own node do not all collapse onto one point. Then a usable torso/body node, then the
// authored name if the shape holds it, else empty (the caller keeps the unit position).
template <class Has, class Position>
inline std::string weaponNodePlace(const std::string& wanted, const std::vector<std::string>& weaponNodes,
    const std::vector<std::string>& shapeNodes, Has has, Position position, long slot)
{
    glm::vec3 p;
    const bool found = has(wanted) && position(wanted, p);
    if (found && weaponNodePlaceUsable(p)) return wanted;

    std::string base = wanted;
    while (!base.empty() && std::isdigit(static_cast<unsigned char>(base.back()))) base.pop_back();
    if (base != wanted && has(base) && position(base, p) && weaponNodePlaceUsable(p)) return base;

    const std::string wantedLower = weaponNodeLower(wanted);
    const int wantSide = weaponNodeSide(wanted), wantPart = weaponNodePart(wanted);
    struct Pick { const std::string* name; int sideRank; int partRank; };
    std::vector<Pick> picks;
    const auto consider = [&](const std::string& n) {
        if (n.empty() || weaponNodeLower(n) == wantedLower) return;
        if (!has(n) || !position(n, p) || !weaponNodePlaceUsable(p)) return;
        const int cs = weaponNodeSide(n), cp = weaponNodePart(n);
        const int sideRank = (wantSide < 0 || cs == wantSide) ? 0 : (cs < 0 ? 2 : 1);
        const int partRank = (wantPart == 0 || wantPart == 1) ? (cp == wantPart ? 0 : 1) : (cp == 0 ? 0 : 1);
        picks.push_back({&n, sideRank, partRank});
    };
    for (const auto& n : weaponNodes) consider(n);
    for (const auto& n : shapeNodes) {
        if (weaponNodeLower(n).rfind("weapon_", 0) != 0) continue;
        const std::string lower = weaponNodeLower(n);
        bool declared = false;
        for (const auto& w : weaponNodes) if (weaponNodeLower(w) == lower) { declared = true; break; }
        if (!declared) consider(n);
    }
    if (!picks.empty()) {
        int bestSide = 99, bestPart = 99;
        for (const auto& pk : picks)
            if (std::make_pair(pk.sideRank, pk.partRank) < std::make_pair(bestSide, bestPart))
                bestSide = pk.sideRank, bestPart = pk.partRank;
        std::vector<const std::string*> tied;
        for (const auto& pk : picks) if (pk.sideRank == bestSide && pk.partRank == bestPart) tied.push_back(pk.name);
        const long n = static_cast<long>(tied.size());
        return *tied[static_cast<size_t>(((slot % n) + n) % n)];
    }

    std::vector<const std::string*> torso, other;
    for (const auto& n : shapeNodes) {
        if (n.empty() || weaponNodeLower(n) == wantedLower || !has(n) || !position(n, p) || !weaponNodePlaceUsable(p)) continue;
        const std::string l = weaponNodeLower(n);
        if (l.rfind("weapon_", 0) == 0 || l.rfind("smoke", 0) == 0 || l.rfind("jumpjet", 0) == 0 || l.rfind("dust_", 0) == 0
            || l.rfind("spotlight", 0) == 0 || l.rfind("slcircle", 0) == 0) continue;
        if (l == "joint_torso" || l == "cockpit" || l.find("torso") != std::string::npos || l.find("spine") != std::string::npos) torso.push_back(&n);
        else other.push_back(&n);
    }
    const auto& tier = !torso.empty() ? torso : other;
    if (!tier.empty()) {
        const long n = static_cast<long>(tier.size());
        return *tier[static_cast<size_t>(((slot % n) + n) % n)];
    }
    return found ? wanted : std::string();
}

// Muzzle FX frame for one presentation frame. WHY: a bolt stops refreshing its own position once gameplay retires
// it (an MG bolt one tick after the hit), but its muzzle flash plays on; it must stay on the owner's live hardpoint.
// yawDeg is the firing heading in GameObject::getRotation's convention (forward = (sin r, -cos r)).
struct MuzzlePresentationFrame { glm::vec3 at; float yawDeg; };
// The stock machine gun flash (MG_flare) is authored to live 2 s: a white star stays on the gun long after the shot. Each shot is a bolt with a
// flash of its own, so ending it this long after its own start leaves the burst as it is.
inline constexpr float kMgFlashSeconds = 0.15f;
inline bool muzzleFlashOver(std::string_view effectName, double secondsSinceShot)
{
    return secondsSinceShot >= kMgFlashSeconds && std::ranges::equal(effectName, std::string_view("mg_flare"),
        [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; });
}
inline MuzzlePresentationFrame muzzlePresentationFrame(const glm::vec3* liveHardpoint, const glm::vec3& spawnAt,
    const glm::vec3& aim, float fallbackYawDeg)
{
    const glm::vec3 at = liveHardpoint ? *liveHardpoint : spawnAt;
    const glm::vec2 toAim(aim.x - at.x, aim.y - at.y);
    if (glm::dot(toAim, toAim) < 1e-6f) return {at, fallbackYawDeg};
    return {at, glm::degrees(std::atan2(toAim.x, -toAim.y))};
}
