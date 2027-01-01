#pragma once
// The pure derivations of a weapon FxPacket, shared by the game's extract/update (code/weaponbolt_update.cpp, weaponbolt_render.cpp)
// and the toy scene's loop (tools/toy_scene/toy_fx.cpp), so toy and game build the same packet from the same inputs.
// Header-only on purpose: doctest tests/unit/test_fx_packet_parity.cpp links nothing but glm and beam_vfx.h.
#include "../GameOS/gameos/beam_vfx.h"
#include "math/glm_config.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace mc2::fx_packet {

// A beam's four edge vertices (and the vertical side vertices): `start`/`end` straddled by `width` along the in-plane normal of `direction`.
inline void buildBeamVertices(glm::vec3* edge, glm::vec3* side, const glm::vec3& start, const glm::vec3& end, const glm::vec3& direction, float width) {
    for (int i = 0; i < 4; i += 2) {
        edge[i] = edge[i + 1] = side[i] = side[i + 1] = i == 0 ? start : end;
        edge[i].x -= direction.y * width;
        edge[i].y += direction.x * width;
        edge[i + 1].x += direction.y * width;
        edge[i + 1].y -= direction.x * width;
        side[i].z += width;
        side[i + 1].z -= width;
    }
}

// A projectile's head bulge (edge 0/1/3) and tail (edge 2).
inline void buildProjectileVertices(glm::vec3* edge, const glm::vec3& head, const glm::vec3& direction, float width, float bulgeLength, float length) {
    edge[0] = edge[1] = edge[3] = head - direction * bulgeLength;
    edge[1].x += direction.y * width;
    edge[1].y -= direction.x * width;
    edge[0].x -= direction.y * width;
    edge[0].y += direction.x * width;
    edge[2] = head - direction * length;
}

// How far behind its head a bolt is drawn: `wanted`, but never back past the gun it left. A fresh bolt's full tail stuck out of the
// shooter's back.
inline float tailFromGun(float wanted, const glm::vec3& head, const glm::vec3& tail, const glm::vec3& gun) {
    const glm::vec3 axis = head - tail;
    const float len = glm::length(axis);
    return len > 1e-3f ? std::clamp(glm::dot(head - gun, axis) / len, 0.0f, wanted) : 0.0f;
}

// One frame of a bolt's flight (WeaponBolt::update): a unit direction on the first frame, otherwise scaled by `distance`; an arcing bolt keeps `velocity.z * dt` as its height step.
inline glm::vec3 flightStep(glm::vec3 velocity, float distance, float dt, bool arcing, bool firstFrame) {
    float height = 0.0f;
    if (arcing) {
        height = velocity.z * dt;
        velocity.z = 0.0f;
    }
    if (glm::length(velocity) != 0.0f)
        velocity = glm::normalize(velocity);
    if (!firstFrame) {
        velocity *= distance;
        if (arcing) velocity.z = height;
    }
    return velocity;
}

// The procedural-beam payload of an extracted beam: profile from the sprite name, scroll phase from startUV, the seed from the beam's first edge vertex in MISSION
// coordinates (the toy adds its patch origin so the seed equals the game's for the same shot).
inline unsigned beamPayload(std::string_view texture, float startUV, float unitLength, float uvRepeat, const glm::vec3& edge0Mission) {
    const unsigned profile = beam_vfx::profileForTexture(texture);
    return profile ? beam_vfx::packPayload(profile, startUV, unitLength, uvRepeat, beam_vfx::beamSeed(&edge0Mission.x)) : 0u;
}

// Seconds a salvo's bolt flies launch -> aim: a missile bolt travels at twice the type's velocity; the packet clamps it to the ripple-fire range.
inline float missileFlightSeconds(const glm::vec3& launch, const glm::vec3& aim, float velocity) {
    return std::clamp(glm::length(aim - launch) / std::max(2.0f * velocity, 1.0f), 0.3f, 20.0f);
}

// One missile bolt as the salvo grouping sees it.
struct SalvoMember {
    int kind = -1;
    glm::vec3 aim{0.0f};
    uint32_t shooter = 0;
    uint32_t watchId = 0;
    int packetRockets = 1;   // the launcher's rack size, carried by every packet; the sibling bolts ARE the rockets, so it is not a multiplier
    uint32_t salvoId = 0;
    int salvoPlace = 0;
    int salvoSize = 0;
};
struct SalvoSlot { int count = 1; int firstRocket = 0; int chunk = 0; };   // chunk: which pattern of maxRockets a rack over that size continues in
// A stamped bolt's rocket: its own place in the rack. A rack over maxRockets continues in further patterns (chunk 1, 2, ...: a different
// seed, the place's remainder as the rocket), so no two bolts of one rack draw the same rocket.
inline SalvoSlot stampedRocket(int place, int size, int maxRockets) {
    const int chunk = place / maxRockets;
    return {std::min(size - chunk * maxRockets, maxRockets), place % maxRockets, chunk};
}
// Whether member `self` of a list of `n` is the first of its stamped salvo (the one bolt that builds the salvo's rockets). idOf(i) is the stamp, 0 = no stamp or not a missile.
template<class IdOf> inline bool stampedLeader(size_t n, size_t self, IdOf idOf) {
    const uint32_t id = idOf(self);
    if (!id || self >= n) return false;
    for (size_t i = 0; i < self; ++i) if (idOf(i) == id) return false;
    return true;
}
// Each simulation bolt is one rocket. Rocket count of the salvo `self` belongs to and the index of its first rocket (bolts ripple in watch id order).
inline SalvoSlot salvoSlot(const SalvoMember& self, const SalvoMember* all, size_t n, int maxRockets) {
    if (self.salvoId) return stampedRocket(self.salvoPlace, self.salvoSize, maxRockets);
    int siblings = 0, before = 0;
    for (size_t i = 0; i < n; ++i) {
        const SalvoMember& other = all[i];
        if (other.salvoId || other.kind != self.kind || other.aim != self.aim || other.shooter != self.shooter) continue;
        ++siblings;
        if (other.watchId < self.watchId) ++before;
    }
    SalvoSlot slot;
    slot.count = std::min(siblings, maxRockets);
    slot.firstRocket = std::min(before, slot.count - 1);
    return slot;
}

// Whether a missile bolt draws its salvo this frame (flying, or fading its trail after the hit).
inline bool drawsSalvoModels(bool hasModels, bool /*hitTarget*/, float /*landed*/) {
    return hasModels;   // the draw skips the bodies once landed and keeps fading the trail
}

}  // namespace mc2::fx_packet
