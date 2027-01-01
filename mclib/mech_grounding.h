#pragma once
// Imported clips omit BT's GrounderIK pass. Solve the legs against their soles;
// the pelvis/torso and the simulation's position remain exactly as authored.
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include "math/mc2_xform.h"

namespace mc2ground {
constexpr float kMaxStrideGain = 2.5f;
// These are Assimp/glTF joint globals, before the MC2 axis conjugation. Keep
// their column convention explicit when crossing the engine's row adapters.
inline glm::mat4 columnRotation(const glm::quat& q) {
    return glm::transpose(mc2::math::rotationMatrix(q));
}
inline glm::quat columnQuaternion(const glm::mat4& m) {
    return mc2::math::quatFromRotation(glm::transpose(m));
}
struct Point { int bone; glm::vec3 local; };
struct Leg {
    int thigh = -1, calf = -1, foot = -1;
    glm::mat4 restFoot{1.0f};
    std::vector<Point> sole;
    std::vector<int> children;
    // The knee's hinge axis in the thigh bone's frame, from the most bent pose seen (learnHinges), and that pose's bend
    // (sine of the knee angle). A leg the clip holds straight has no bend plane of its own; the knee bends about this.
    glm::vec3 hinge{0.0f};
    float hingeBend = 0.0f;
};
struct Rig { std::array<Leg, 2> legs; float floor = 0.0f; };

// Below this bend (sine of the knee angle) a leg's own knee plane gives way to its hinge axis.
inline constexpr float kStraightLeg = 0.05f;
// How far past its leg's reach (share of the reach) a held foot may go before it steps: what the solve cannot reach
// drags the foot, so this stays well under a centimetre on the largest rigs.
inline constexpr float kReachSlack = 0.0002f;
// Learn each knee's hinge axis from a clip's poses (Assimp joint globals, column convention): the most bent pose of all
// the clips given wins, so call it for every clip before building any track.
inline void learnHinges(Rig& rig, const std::vector<std::vector<glm::mat4>>& poses) {
    for (const auto& pose : poses)
        for (auto& leg : rig.legs) {
            if (leg.thigh < 0 || leg.calf < 0 || leg.foot < 0 || static_cast<size_t>(std::max({leg.thigh, leg.calf, leg.foot})) >= pose.size())
                continue;
            const glm::vec3 hip(pose[leg.thigh][3]), knee(pose[leg.calf][3]), ankle(pose[leg.foot][3]);
            const glm::vec3 axis = glm::cross(knee - hip, ankle - knee);
            const float lengths = glm::length(knee - hip) * glm::length(ankle - knee);
            if (!(lengths > 0.0f)) continue;
            const float bend = glm::length(axis) / lengths;
            if (bend <= leg.hingeBend) continue;
            leg.hinge = glm::normalize(glm::inverse(glm::mat3(pose[leg.thigh])) * axis);
            leg.hingeBend = bend;
        }
}

inline auto between(glm::vec3 a, glm::vec3 b) {
    a = glm::normalize(a); b = glm::normalize(b);
    const float d = glm::dot(a, b);
    if (d < -0.9999f) {
        glm::vec3 axis = glm::cross(a, glm::vec3(1, 0, 0));
        if (glm::dot(axis, axis) < 1e-8f) axis = glm::cross(a, glm::vec3(0, 1, 0));
        return glm::angleAxis(3.14159265f, glm::normalize(axis));
    }
    const glm::vec3 v = glm::cross(a, b);
    return glm::normalize(mc2::math::quatXYZW(v.x, v.y, v.z, 1.0f + d));
}

inline glm::mat4 moveBone(const glm::mat4& old, glm::vec3 pos, glm::quat rotation) {
    glm::mat4 out = columnRotation(rotation) * old;
    out[3] = glm::vec4(pos, 1.0f);
    return out;
}

// legLift[side] (clip units, optional): how far that leg's sole rides above the shared floor, so each foot rests on
// the surface under itself (FOOT-GROUNDING-1). Limited to what the leg reaches.
inline void solve(const Rig& rig, std::vector<glm::mat4>& pose, const float* legLift = nullptr,
                  const std::array<glm::vec3, 2>* planted = nullptr,
                  const std::array<glm::quat, 2>* footRotations = nullptr) {
    if (rig.legs[0].sole.empty() || rig.legs[1].sole.empty()) return;
    // Legs have disjoint descendants; read each bone before replacing it.
    const auto& original = pose;
    // Swing height is measured at the authored sole, not the ankle: a toe-down
    // (pushed-off) foot has a high ankle but a low toe, and lifting the ankle by
    // its own height and then the sole again folded the rear leg to hip height.
    std::array<float, 2> authoredSole{1e30f, 1e30f};
    for (int side = 0; !footRotations && side < 2; ++side)
        for (const Point& p : rig.legs[side].sole)
            authoredSole[side] = std::min(authoredSole[side],
                                          (original[p.bone] * glm::vec4(p.local, 1.0f)).y);
    const float lowSole = std::min(authoredSole[0], authoredSole[1]);
    for (int side = 0; side < 2; ++side) {
        const Leg& leg = rig.legs[side];
        const glm::mat4 foot = original[leg.foot];
        const glm::vec3 hip(original[leg.thigh][3]), knee(original[leg.calf][3]), ankle(foot[3]);
        const float upper = glm::length(knee - hip), lower = glm::length(ankle - knee);
        if (upper < 1e-6f || lower < 1e-6f) continue;
        const float swing = std::max(0.0f, authoredSole[side] - lowSole);
        // Preserve heading and the rig's foot axes; ground contact removes only tilt.
        glm::quat rot;
        if (footRotations) rot = (*footRotations)[side];
        else {
            const glm::mat4 delta = foot * glm::inverse(leg.restFoot);
            const float yaw = std::atan2(delta[2].x, delta[2].z);
            const glm::quat level = glm::angleAxis(yaw, glm::vec3(0, 1, 0)) * columnQuaternion(leg.restFoot);
            const float band = std::max(1e-5f, (upper + lower) * 0.1f);
            rot = glm::slerp(level, columnQuaternion(foot), std::clamp(swing / band, 0.0f, 1.0f));
        }
        glm::mat4 placed = columnRotation(rot);
        const glm::mat4 invFoot = glm::inverse(foot);
        float soleY = 1e30f;
        if (!footRotations) for (const Point& p : leg.sole) {
            const glm::vec4 local = invFoot * original[p.bone] * glm::vec4(p.local, 1.0f);
            soleY = std::min(soleY, (placed * local).y);
        }
        // Keep a reachable ankle on the contact plane, shortening only fore/aft reach.
        const float reach = (upper + lower) * 0.99999f;
        const float soleHeight = planted ? (*planted)[side].y : rig.floor + swing - soleY;
        const float lift = legLift ? std::clamp(legLift[side], -reach - (soleHeight - hip.y), reach - (soleHeight - hip.y)) : 0.0f;
        glm::vec3 target(ankle.x, soleHeight + lift, ankle.z);
        if (planted) {
            target = (*planted)[side];
            target.y = std::clamp(target.y + lift, hip.y - reach, hip.y + reach);
            // A foot over a dip lifts the contact plane away from the flat one the stance anchor was chosen on, and the
            // leg may not reach it: the clamp below would then drag the foot along with the body. The foot stays
            // planted and rides only as deep into the dip as the leg allows (back toward the flat plane); past that the
            // foot hands over to the authored ankle (which the clip itself plants), over a third of a leg.
            const float flatY = (*planted)[side].y;
            const float planeXZLen = glm::length(glm::vec2(target.x - hip.x, target.z - hip.z));
            const float deepest = std::sqrt(std::max(0.0f, reach * reach - planeXZLen * planeXZLen));
            if (std::abs(target.y - hip.y) > deepest) {
                const auto [low, high] = std::minmax(target.y, flatY);
                target.y = std::clamp(hip.y + std::copysign(deepest, target.y - hip.y), low, high);
            }
            const float planeY = target.y - hip.y;
            const float planeXZ = std::sqrt(std::max(0.0f, reach * reach - planeY * planeY));
            const float excess = planeXZLen - planeXZ;
            if (excess > 0.0f) {
                const float t = std::clamp(excess / (0.3f * reach), 0.0f, 1.0f), blend = t * t * (3.0f - 2.0f * t);
                target.x += (ankle.x - target.x) * blend;
                target.z += (ankle.z - target.z) * blend;
            }
        }
        const float dy = target.y - hip.y;
        const float maxXZ = std::sqrt(std::max(0.0f, reach * reach - dy * dy));
        glm::vec3 xz(target.x - hip.x, 0, target.z - hip.z);
        const float xzLen = glm::length(xz);
        if (xzLen > maxXZ && xzLen > 1e-6f) {
            xz *= maxXZ / xzLen; target.x = hip.x + xz.x; target.z = hip.z + xz.z;
        }
        const glm::vec3 ray = target - hip;
        const float distance = glm::length(ray);
        if (distance < 1e-6f || distance > upper + lower) continue;
        const glm::vec3 direction = ray / distance;
        // Bend inside the authored leg plane on the authored side; the knee's offset
        // from the NEW hip-ankle line changes sign when the target moves far, which
        // flipped a reverse knee forward.
        glm::vec3 plane = glm::cross(knee - hip, ankle - knee);
        glm::vec3 bend = glm::cross(plane, direction);
        if (glm::dot(glm::cross(plane, ankle - hip), knee - hip) < 0.0f) bend = -bend;
        // A leg the clip holds (nearly) straight: its own plane is noise, and so is the knee's side, and the leg was left
        // unsolved with the foot off its target. The knee bends about its hinge instead, the leg's own plane taking
        // over as it bends.
        const float planeLength = glm::length(plane), straight = kStraightLeg * upper * lower;
        if (planeLength < straight && glm::dot(leg.hinge, leg.hinge) > 0.0f) {
            const glm::vec3 axis = glm::normalize(glm::mat3(original[leg.thigh]) * leg.hinge);
            glm::vec3 own = planeLength > 0.0f ? plane / planeLength : glm::vec3(0.0f);
            if (glm::dot(own, axis) < 0.0f) own = -own;
            const float t = planeLength / straight;
            plane = axis * (1.0f - t) + own * t;
            bend = glm::cross(direction, plane);
        }
        if (glm::dot(plane, plane) < 1e-12f || glm::dot(bend, bend) < 1e-12f) continue;
        bend = glm::normalize(bend);
        const float along = (upper * upper - lower * lower + distance * distance) / (2 * distance);
        const glm::vec3 newKnee = hip + direction * along +
            bend * std::sqrt(std::max(0.0f, upper * upper - along * along));
        pose[leg.thigh] = moveBone(original[leg.thigh], hip, between(knee - hip, newKnee - hip));
        pose[leg.calf] = moveBone(original[leg.calf], newKnee, between(ankle - knee, target - newKnee));
        placed[3] = glm::vec4(target, 1.0f);
        pose[leg.foot] = placed;
        const glm::mat4 correction = placed * invFoot;
        for (int child : leg.children) pose[child] = correction * original[child];
    }
}

// Height of the pose's lowest sole point above the floor (clip units; below it: negative). 0 for a rig without soles.
inline float soleGap(const Rig& rig, const std::vector<glm::mat4>& pose) {
    float low = 1e30f;
    for (const Leg& leg : rig.legs)
        for (const Point& p : leg.sole) low = std::min(low, (pose[p.bone] * glm::vec4(p.local, 1.0f)).y);
    return low < 1e29f ? low - rig.floor : 0.0f;
}

// The drawn loop on uneven ground: the clip stays the pose, each foot is only moved up or down with the ground under it
// and, near the ground, tilted with its slope; the knee follows (solve). A leg that would have to stretch lowers the hips
// instead, at most kHipDrop of a leg. A toe the clip itself drives deeper than kToeSlack of a leg into the ground is raised
// to there. under(point): ground height below a point against the ground below the root (clip units). On flat ground, with
// no such toe, the pose is left untouched (false).
inline constexpr float kHipDrop = 0.15f, kToeSlack = 0.01f, kTiltBand = 0.12f;
template<class Under>
bool followGround(const Rig& rig, std::vector<glm::mat4>& pose, const Under& under) {
    std::array<glm::vec3, 2> targets;
    std::array<glm::quat, 2> rotations;
    float drop = 0.0f;
    bool moved = false;
    for (int side = 0; side < 2; ++side) {
        const Leg& leg = rig.legs[side];
        if (leg.thigh < 0 || leg.calf < 0 || leg.foot < 0 || leg.sole.empty()) return false;
        const glm::vec3 hip(pose[leg.thigh][3]), knee(pose[leg.calf][3]), ankle(pose[leg.foot][3]);
        const float length = glm::length(knee - hip) + glm::length(ankle - knee), band = kTiltBand * length, step = 0.1f * length;
        if (!(length > 0.0f)) return false;
        float sole = 1e30f;
        for (const Point& p : leg.sole) sole = std::min(sole, (pose[p.bone] * glm::vec4(p.local, 1.0f)).y);
        const float lift = under(ankle);
        // How much the foot belongs to the ground: 1 standing, 0 once its sole is a band above it.
        const float up = std::clamp((sole - rig.floor) / band, 0.0f, 1.0f), stand = 1.0f - up * up * (3.0f - 2.0f * up);
        glm::vec3 slope(0.0f);
        if (stand > 0.0f) {
            slope.x = (under(ankle + glm::vec3(step, 0, 0)) - under(ankle - glm::vec3(step, 0, 0))) / (2 * step) * stand;
            slope.z = (under(ankle + glm::vec3(0, 0, step)) - under(ankle - glm::vec3(0, 0, step))) / (2 * step) * stand;
        }
        const glm::quat tilt = between(glm::vec3(0, 1, 0), glm::vec3(-slope.x, 1, -slope.z));
        const glm::mat3 turn(columnRotation(tilt));
        glm::vec3 target = ankle;   // tilted about the ankle: moving it sideways with the slope kinked the leg
        target.y += lift;
        float deep = 0.0f;   // deepest sole point under the ground's plane at this foot
        for (const Point& p : leg.sole) {
            const glm::vec3 at = target + turn * (glm::vec3(pose[p.bone] * glm::vec4(p.local, 1.0f)) - ankle);
            deep = std::max(deep, rig.floor + lift + slope.x * (at.x - ankle.x) + slope.z * (at.z - ankle.z) - at.y);
        }
        target.y += std::max(0.0f, deep - kToeSlack * length);
        targets[side] = target;
        rotations[side] = glm::normalize(tilt * columnQuaternion(pose[leg.foot]));
        moved |= glm::length(target - ankle) > 1e-4f * length || glm::length(slope) > 1e-3f;
        const float across = glm::length(glm::vec2(target.x - hip.x, target.z - hip.z)), reach = 0.9999f * length;
        const float need = hip.y - target.y - std::sqrt(std::max(0.0f, reach * reach - across * across));
        drop = std::max(drop, std::min(need, kHipDrop * length));
    }
    if (!moved) return false;
    for (auto& bone : pose) bone[3].y -= drop;
    solve(rig, pose, nullptr, &targets, &rotations);
    return true;
}

// Clip-phase targets, shared by every instance. No previous-frame foot positions.
// Build from the *grounded* pose: reach limiting can move an authored ankle.
struct PlantTrack {
    std::vector<std::array<glm::vec3, 2>> feet;
    std::vector<std::array<bool, 2>> contact;
    std::vector<std::array<glm::quat, 2>> rotations;
    float direction = 1.0f;            // +1 forward clips, -1 reverse
    // Stride gain (render only). A clip's stride per authored cycle is short for its mech's gesture speed, so locking the
    // feet to the ground forces a quick shuffle. The draw may lengthen the stride by `gain`: every foot target moves
    // along the clip's travel axis to pivotZ + gain * (z - pivotZ), the clip's phase advances by travel / gain, and a
    // stance stays planted. maxGain is the largest gain at which every stance foot stays inside the leg's comfortable reach.
    std::array<float, 2> pivotZ{};
    float maxGain = 1.0f;
    float legLength = 0.0f;   // hip-knee-ankle length of the rest rig (clip units), sizes a mech's natural cadence
    // The clock's cumulative travel per frame (the curve the phase advances on). The body moves evenly through a tick
    // in travel, not in phase, so a toe-off or touchdown inside a tick falls at its share of the tick's travel.
    std::vector<float> distance;
    // Each hip per frame (clip units, the body's frame) and each leg's reach there (hip to knee to ankle: a leg with more
    // joints than these changes it with the pose): a held foot the body carries out of that reach has to step
    // (advanceAnchors). No hips: the reach is unknown and only the yaw since plant starts a step.
    std::vector<std::array<glm::vec3, 2>> hips;
    std::vector<std::array<float, 2>> reach;
    // Each foot's own swing in the clip, toe-off phase and toe-off to touchdown, and how high the clip lifts a foot: a
    // forced step borrows its pose and its height.
    std::array<float, 2> toeOff{}, swingSpan{}, swingPeak{};
    float stretch(float z, int side, float gain) const { return pivotZ[side] + gain * (z - pivotZ[side]); }
    // How far a foot target lies outside the leg's reach at `phase` (clip units; 0 or less inside): past it the solve
    // can no longer put the foot on its target.
    float outsideReach(const glm::vec3& target, float phase, int side) const {
        const Leg leg = legAt(phase, side);
        return outsideLeg(target, leg.hip, leg.length);
    }
    // A leg's hip and reach at `phase` (reach 0: unknown).
    struct Leg { glm::vec3 hip{}; float length = 0.0f; };
    Leg legAt(float phase, int side) const {
        if (hips.empty() || reach.size() != hips.size()) return {};
        const float f = (phase - std::floor(phase)) * hips.size();
        const size_t i = static_cast<size_t>(f) % hips.size(), j = (i + 1) % hips.size();
        const float t = f - std::floor(f);
        return {glm::mix(hips[i][side], hips[j][side], t), reach[i][side] + (reach[j][side] - reach[i][side]) * t};
    }
    static float outsideLeg(const glm::vec3& target, const glm::vec3& hip, float length) {
        if (!(length > 0.0f)) return 0.0f;
        const float limit = length * .99999f, dy = target.y - hip.y;
        const float radius = std::sqrt(std::max(0.0f, limit * limit - dy * dy));
        return std::max(std::abs(dy) - limit, glm::length(glm::vec2(target.x - hip.x, target.z - hip.z)) - radius) -
               kReachSlack * length;
    }
    // Travel from `from` forward to `to` (clip units); the phase share when there is no curve.
    float travelBetween(float from, float to) const {
        const float span = to - from - std::floor(to - from);
        if (distance.size() < 2) return span;
        const auto at = [&](float phase) {
            const float f = (phase - std::floor(phase)) * static_cast<float>(distance.size() - 1);
            const size_t i = std::min(static_cast<size_t>(f), distance.size() - 2);
            return distance[i] + (distance[i + 1] - distance[i]) * (f - static_cast<float>(i));
        };
        const float d = at(to) - at(from);
        return d < 0.0f || (d == 0.0f && span > 0.5f) ? d + distance.back() : d;
    }
    // A foot is in a stance while this frame and the next both have contact (the FOOT_DRIFT audit reads it the same way).
    bool stance(size_t frame, int side) const {
        const size_t n = contact.size();
        return n > 0 && contact[frame % n][side] && contact[(frame + 1) % n][side];
    }
    bool stanceAt(float phase, int side) const {
        return !contact.empty() && stance(static_cast<size_t>((phase - std::floor(phase)) * contact.size()) % contact.size(), side);
    }
    // Share of a cycle from `phase` to the start of the foot's next stance; 0 when the foot never lands.
    float untilTouchdown(float phase, int side) const {
        const size_t n = contact.size();
        if (n == 0) return 0.0f;
        const float at = (phase - std::floor(phase)) * n;
        const size_t frame = static_cast<size_t>(at) % n;
        for (size_t k = 1; k <= n; ++k) {
            const size_t g = (frame + k) % n;
            if (stance(g, side) && !stance(g + n - 1, side)) return (static_cast<float>(frame + k) - at) / n;
        }
        return 0.0f;
    }
    std::array<glm::quat, 2> sampleRotations(float phase) const {
        const float f = (phase - std::floor(phase)) * rotations.size();
        const size_t i = static_cast<size_t>(f) % rotations.size(), j = (i + 1) % rotations.size();
        std::array<glm::quat, 2> out;
        for (int side = 0; side < 2; ++side)
            out[side] = glm::slerp(rotations[i][side], rotations[j][side], f - std::floor(f));
        return out;
    }
    std::array<glm::vec3, 2> sample(float phase, float gain = 1.0f) const {
        const float f = (phase - std::floor(phase)) * feet.size();
        const size_t i = static_cast<size_t>(f) % feet.size(), j = (i + 1) % feet.size();
        std::array<glm::vec3, 2> out;
        for (int side = 0; side < 2; ++side) {
            out[side] = glm::mix(feet[i][side], feet[j][side], f - std::floor(f));
            out[side].z = stretch(out[side].z, side, gain);
        }
        return out;
    }
};

// A body-frame vector seen from a body that yawed by `degrees` (clip axes, Y up; a positive sim heading step is a
// negative angle here). Shared by the anchor update and the draw so the two agree exactly.
inline glm::vec3 yawBody(const glm::vec3& v, float degrees) {
    const float a = degrees * (3.14159265f / 180.0f), c = std::cos(a), s = std::sin(a);
    return glm::vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}
// Share of a cycle from `from` forward to `to` (0 to 1).
inline float phaseSince(float to, float from) { const float d = to - from; return d - std::floor(d); }

// World lock of the planted feet (render only, advanced once a sim tick). A planted foot stays where it touched down in
// the world: each tick carries that place back into the body's frame by the body's actual travel and heading step,
// exactly, whatever the path (a grid corner turns the legs 24 degrees in one tick). The clip supplies only the planted
// foot's height and where the next touchdown lands. A lifted foot keeps the offset it had from the clip at toe-off and
// sheds it over its swing, so it lands on the clip's own touchdown. Toe-off and touchdown fall between two ticks: the
// draw holds the foot up to the toe-off and from the touchdown, so no part of a tick drags a planted foot.
struct FootAnchor {
    enum class Event : unsigned char { None, Lifted, Landed };   // what happened to the foot inside the last tick
    glm::vec3 target{}, previous{};   // body-frame foot target (clip units) at this tick and at the last one
    glm::vec3 offset{};               // target minus the clip's own target at this tick
    glm::vec3 lift{};                 // offset at toe-off, shed over the swing
    glm::vec3 landed{};               // body-frame target at the touchdown inside the last tick
    float yaw = 0.0f, previousYaw = 0.0f, liftYaw = 0.0f, landedYaw = 0.0f;   // foot yaw against the clip's (yawBody's sign)
    float phase = 0.0f, previousPhase = 0.0f;   // clip phase at this tick and the last one
    float liftPhase = 0.0f, liftSpan = 0.0f;    // toe-off phase, and toe-off to touchdown (share of a cycle)
    float eventPhase = 0.0f, eventAlpha = 0.0f; // the toe-off or touchdown inside the last tick: its phase and tick share
    Event event = Event::None;
    bool down = false;   // in a stance this tick
    bool held = false;   // planted for the whole of the last tick: the draw holds it exactly
    // A step the body forced out of a stance (the held foot left its leg's reach, or the body turned too far under it):
    // the foot swings over lift/liftPhase/liftSpan, through the clip's own swing pose, to a new plant on the clip's target.
    // It leaves from where the foot stood, which stays put in the world (body frame at this tick's start and end, with
    // the foot's yaw), so the foot moves only as fast as it lifts.
    bool stepping = false;
    glm::vec3 stepFrom{}, stepFromEnd{};
    float stepYaw = 0.0f, stepYawEnd = 0.0f;
    float stepHeight = 0.0f;  // how much of the clip's swing height the step lifts (a short step lifts less)
    float stepLandY = 0.0f;   // the clip's foot height where the step lands
    // The step began at this tick's start across a clip change: the clip's phase stands still through the tick's draws,
    // so the step goes on by the draw's share of the tick instead.
    bool stepByShare = false;
    float stepTickFrom = -1.0f;   // this tick's start phase for a step's landing prediction; -1 across a clip change
    // A stance that starts and ends inside one tick (a run's contact can be shorter than a tick): planted at the event,
    // lifted again at offPhase (offAlpha of the tick). The draws before its touchdown still swing on `approach`.
    float offPhase = -1.0f, offAlpha = 0.0f;
    struct Swing { glm::vec3 lift{}; float yaw = 0.0f, phase = 0.0f, span = 0.0f; } approach;
};
// Turn of the body over a planted foot (degrees) past which the foot steps rather than twist further on the ground.
inline constexpr float kStepYaw = 30.0f;
// A forced step takes this share of the foot's own swing in the clip, and no more than kStepLongest of a cycle (a run's
// swing can fill most of its cycle).
inline constexpr float kStepShare = 0.5f;
inline constexpr float kStepLongest = 0.2f;
// A forced step lifts in place over its first kStepRise, crosses, and comes down over its last kStepRise. A held foot that would leave reach within the
// next kStepLead of a step (before its own toe-off) steps now, so it is off the ground before the body pulls it away.
inline constexpr float kStepRise = 0.2f;
inline constexpr float kStepLead = 0.45f;
// One sim tick of the body: travel in the body's frame before the tick's turn (clip units), and the turn (yawBody sign).
struct AnchorStep { glm::vec3 travel{}; float turn = 0.0f; };

// How much of the toe-off offset a lifted foot still carries at `phase`: all of it up to toe-off, none from touchdown on.
inline float swingCarry(float liftPhase, float liftSpan, float phase) {
    // Measured forward from toe-off only: a swing can fill most of a cycle (over 80% of some run clips), and a window
    // reaching back before toe-off would wrap onto the touchdown and land the foot still carrying its offset.
    if (liftSpan <= 0.0f) return 0.0f;
    const float since = phaseSince(phase, liftPhase);
    if (since >= liftSpan) return 0.0f;
    const float t = 1.0f - since / liftSpan;
    return t * t * (3.0f - 2.0f * t);
}
inline float swingCarry(const FootAnchor& a, float phase) { return swingCarry(a.liftPhase, a.liftSpan, phase); }
// The first frame boundary after `from`, up to `to`, at which the foot's stance starts (`landing`) or ends; -1 if none.
inline float stanceBoundary(const PlantTrack& track, float from, float to, int side, bool landing) {
    const size_t n = track.contact.size();
    if (n == 0) return -1.0f;
    const float span = phaseSince(to, from), start = (from - std::floor(from)) * n;
    for (size_t k = 1; k <= n; ++k) {
        const size_t g = (static_cast<size_t>(start) + k) % n;
        const float at = static_cast<float>(static_cast<size_t>(start) + k) / n;
        if (phaseSince(at, from) > span) break;
        if (track.stance(g, side) == landing && track.stance(g + n - 1, side) != landing) return at - std::floor(at);
    }
    return -1.0f;
}
// The body-frame place a foot held at `from` (at tick share `fromAlpha`) has at tick share `alpha` of the step. The body
// travels along its heading at the tick's start while it turns, so in the frame it has at `fromAlpha` its travel is
// already turned by that share of the turn.
inline glm::vec3 heldAt(const glm::vec3& from, float fromAlpha, const AnchorStep& step, float alpha) {
    return yawBody(from - yawBody(step.travel, step.turn * fromAlpha) * (alpha - fromAlpha), step.turn * (alpha - fromAlpha));
}
// A forced step's span: kStepShare of the foot's own swing in the clip.
inline float stepSpan(const PlantTrack& track, int side) {
    return track.swingSpan[side] > 0.0f ? std::min(kStepShare * track.swingSpan[side], kStepLongest) : kStepLongest;
}
// Start a forced step of `a` at `liftPhase` from `from` (body frame, with the foot's yaw `yaw`), the place it stood at the
// start of the tick `step`. A step shorter than the clip's own stride lifts the foot less, down to half its swing height.
inline void startStep(FootAnchor& a, const PlantTrack& track, int side, const glm::vec3& from, float yaw, float liftPhase,
                      float gain, const AnchorStep& step) {
    a.stepping = true;
    a.stepFrom = from;
    a.stepYaw = yaw;
    a.stepFromEnd = heldAt(from, 0.0f, step, 1.0f);
    a.stepYawEnd = yaw + step.turn;
    a.lift = glm::vec3(0.0f);
    a.liftYaw = 0.0f;
    a.liftPhase = liftPhase - std::floor(liftPhase);
    a.liftSpan = stepSpan(track, side);
    // A step lands planted, inside the clip's stance before its toe-off, when that leaves it time to step. Otherwise it
    // ends in the clip's own swing, which lands it.
    if (!track.stanceAt(a.liftPhase + a.liftSpan, side)) {
        const float off = stanceBoundary(track, a.liftPhase, a.liftPhase + a.liftSpan, side, false);
        const float before = off < 0.0f ? 0.0f : phaseSince(off, a.liftPhase) - 0.5f / track.contact.size();
        if (before >= 0.5f * a.liftSpan) a.liftSpan = before;
    }
    a.stepLandY = track.sample(a.liftPhase + a.liftSpan, gain)[side].y;
    const glm::vec3 stride = track.swingSpan[side] > 0.0f
        ? track.sample(track.toeOff[side] + track.swingSpan[side])[side] - track.sample(track.toeOff[side])[side] : glm::vec3(0.0f);
    const glm::vec3 lift = from - track.sample(liftPhase, gain)[side];
    const float length = glm::length(glm::vec2(stride.x, stride.z));
    a.stepHeight = length > 0.0f ? std::clamp(glm::length(glm::vec2(lift.x, lift.z)) / length, 0.5f, 1.0f) : 0.0f;
}
// The draw at clip `phase` has the foot in the air on a forced step (before the step's touchdown inside the tick, and
// before its end: a step that ends in the clip's swing hands the foot to that swing).
inline bool steppingAt(const FootAnchor& a, float phase) {
    return a.stepping && phaseSince(phase, a.liftPhase) < a.liftSpan &&
           !(a.event == FootAnchor::Event::Landed &&
             phaseSince(phase, a.previousPhase) >= phaseSince(a.eventPhase, a.previousPhase));
}
// Share of a forced step taken at `phase`.
inline float stepProgress(const FootAnchor& a, float phase) {
    if (!(a.liftSpan > 0.0f)) return 1.0f;
    return std::min(1.0f, phaseSince(phase, a.liftPhase) / a.liftSpan);
}
// A forced step's foot `alpha` of the way through the tick (which began at clip phase `tickFrom`; -1 across a clip
// change, when the clip's phase says nothing of the body's travel) at clip `phase` (body
// frame; the arc is the draw's): it leaves its world place for where the clip's target will be at the step's end, with
// the yaw it stood with shed the same way. That landing is predicted from the body going on as in this tick, so it stays
// put in the world while the foot comes down onto it.
inline glm::vec3 stepTarget(const FootAnchor& a, const PlantTrack& track, int side, float gain, const AnchorStep& step,
                            float tickFrom, float phase, float alpha, float& yaw) {
    // The foot rises over the first kStepRise of the step before it moves across, and is over its landing for the last
    // kStepRise as it comes down: it never slides on the ground.
    const float t = std::clamp((stepProgress(a, phase) - kStepRise) / (1.0f - 2.0f * kStepRise), 0.0f, 1.0f), left = 1.0f - t;
    const float carry = left * left * (3.0f - 2.0f * left);
    const glm::vec3 from = heldAt(a.stepFrom, 0.0f, step, alpha);
    const float end = a.liftPhase + a.liftSpan;
    const bool landing = a.event == FootAnchor::Event::Landed;   // inside this tick, at a place already chosen
    if (phaseSince(phase, a.liftPhase) >= a.liftSpan && !landing) {
        // Past its end in the clip's swing: the clip's own swing carries the foot on.
        yaw = 0.0f;
        return track.sample(phase, gain)[side];
    }
    const float tick = tickFrom < 0.0f ? 0.0f : track.travelBetween(tickFrom, phase) / std::max(alpha, 1e-6f);
    const glm::vec3 clipEnd = track.sample(end, gain)[side];
    const glm::vec3 to = landing ? heldAt(a.landed, a.eventAlpha, step, alpha)
                       : tick > 0.0f ? heldAt(clipEnd, alpha + track.travelBetween(phase, end) / tick, step, alpha) : clipEnd;
    yaw = (a.stepYaw + step.turn * alpha) * carry;
    // Height runs straight from where it left to where it lands: the clip's own height on the way is not this step's.
    return glm::vec3(to.x + (from.x - to.x) * carry, a.stepLandY + (from.y - a.stepLandY) * carry,
                     to.z + (from.z - to.z) * carry);
}

// The tick: `locked` says the lock ran at the last tick too (any locked clip), `sameClip` that the clip did not change.
// `start` (body frame, clip units): where the drawn pose has the feet at this tick, for a lock that begins now (from an
// unlocked clip): a foot in a stance is planted right there, a lifted one sheds the difference over its swing, so the
// lock takes over without a fade that would drag the feet. `fade`: the clip the pose is still fading from, over the
// phases it covers in this tick, and the clip's own weight in the blend at the tick's start and end; the drawn leg
// blends both clips' legs, so a held foot keeps inside the blended leg's reach.
struct FadeReach {
    const PlantTrack* track = nullptr;
    float from = 0.0f, to = 0.0f;
    float weightFrom = 0.0f, weightTo = 0.0f;
};
inline void advanceAnchors(std::array<FootAnchor, 2>& feet, const PlantTrack& track, float phase, float gain,
                           const AnchorStep& step, bool locked, bool sameClip,
                           const std::array<glm::vec3, 2>* start = nullptr, const FadeReach& fade = {}, float tickFrom = -1.0f) {
    if (track.feet.empty() || track.contact.empty()) return;
    const auto clip = track.sample(phase, gain);
    if (!locked && start && sameClip && tickFrom >= 0.0f) {
        // The lock begins on a clip that was drawn on its own feet through the last tick (a run clip that was not stride
        // matched for a tick): seed the feet as that tick left them, on the clip's own feet at the tick's start, and let
        // this tick plant, step or lift them like any locked tick. Taking the clip's end pose as the planted place instead
        // walks it back through the tick's turn, which drags a planted foot out of its leg's reach.
        const auto before = track.sample(tickFrom, gain);
        for (int side = 0; side < 2; ++side) {
            FootAnchor& a = feet[side];
            a = FootAnchor{};
            a.down = track.stanceAt(tickFrom, side);
            a.phase = a.previousPhase = tickFrom;
            a.target = a.previous = before[side];
            a.offset = glm::vec3(0.0f);
        }
        locked = true;
    }
    if (!locked && start) {
        for (int side = 0; side < 2; ++side) {
            FootAnchor& a = feet[side];
            const glm::vec3 at = (*start)[side];
            a = FootAnchor{};
            a.down = track.stanceAt(phase, side);
            a.phase = a.previousPhase = phase;
            if (a.down) {
                // Planted through the whole tick: the place at the tick's start that the tick carries onto `at`.
                a.landed = yawBody(at, -step.turn) + step.travel;
                a.event = FootAnchor::Event::Landed;
                a.eventPhase = phase;
                a.target = glm::vec3(at.x, clip[side].y, at.z);
                a.yaw = step.turn;
            } else {
                a.lift = glm::vec3(at.x - clip[side].x, 0.0f, at.z - clip[side].z);
                a.liftPhase = phase;
                a.liftSpan = track.untilTouchdown(phase, side);
                a.target = clip[side] + a.lift * swingCarry(a, phase);
            }
            a.previous = a.target;
            a.offset = a.target - clip[side];
        }
        return;
    }
    for (int side = 0; side < 2; ++side) {
        FootAnchor& a = feet[side];
        const bool stance = track.stanceAt(phase, side);
        const bool wasDown = locked && a.down;
        const float from = a.phase, span = phaseSince(phase, from);
        const glm::vec3 kept = heldAt(a.target, 0.0f, step, 1.0f);   // the last target, still where the world has it
        const float travel = track.travelBetween(from, phase);
        const auto share = [&](float at) {
            return span > 1e-6f && travel > 0.0f ? std::clamp(track.travelBetween(from, at) / travel, 0.0f, 1.0f) : 1.0f;
        };
        // Whether a foot held at `place` (body frame at placeAlpha of the tick) leaves its leg's reach between clip phases
        // `begin` and `end` of this tick. Checked through that part of the tick, not only at its ends: the hip moves and the
        // leg's reach changes with the pose, so a foot can leave reach in the middle of a stance and come back before its
        // end. The drawn leg blends the clip it is fading from, so it is that blended leg's reach. The worst point: how far
        // outside, and the hip there (body frame at `alpha` of the tick).
        struct Reach { float over = -1e30f; glm::vec3 hip{}; float alpha = 0.0f; };
        const auto reachOf = [&](const glm::vec3& place, float placeAlpha, float begin, float end) {
            constexpr int kChecks = 8;
            const float length = phaseSince(end, begin);
            Reach worst;
            for (int k = 0; k <= kChecks; ++k) {
                const float at = begin + length * k / kChecks, alpha = share(at);
                const glm::vec3 held = heldAt(place, placeAlpha, step, alpha);
                const glm::vec3 there(held.x, track.sample(at, gain)[side].y, held.z);
                PlantTrack::Leg leg = track.legAt(at, side);
                const auto faded = fade.track ? fade.track->legAt(fade.from + phaseSince(fade.to, fade.from) * alpha, side)
                                              : PlantTrack::Leg{};
                if (faded.length > 0.0f && leg.length > 0.0f) {
                    const float w = fade.weightFrom + (fade.weightTo - fade.weightFrom) * alpha;
                    leg = {glm::mix(faded.hip, leg.hip, w), faded.length + (leg.length - faded.length) * w};
                }
                const float over = PlantTrack::outsideLeg(there, leg.hip, leg.length);
                if (over > worst.over) worst = {over, leg.hip, alpha};
            }
            return worst;
        };
        const auto outside = [&](const glm::vec3& place, float placeAlpha, float begin, float end) {
            return reachOf(place, placeAlpha, begin, end).over > 0.0f;
        };
        // A forced step lands at its end in the clip's stance, or where the clip's swing it handed over to lands, if that
        // is inside this tick: on the clip's own target, held from there. Where the drawn leg could not keep that place to
        // the tick's end (a turn, a stride gain or a fade moves its reach off the clip's own feet), it lands that much
        // nearer the hip that falls short instead.
        const auto landStep = [&](FootAnchor& a) {
            const float end = a.liftPhase + a.liftSpan;
            const float touched = phaseSince(phase, a.liftPhase) < a.liftSpan ? -1.0f
                                  : track.stanceAt(end, side) ? end : stanceBoundary(track, end, phase, side, true);
            if (touched < 0.0f) return false;
            const float alpha = share(touched);
            a.landed = track.sample(touched, gain)[side];
            for (int pull = 0; pull < 4; ++pull) {
                const Reach worst = reachOf(a.landed, alpha, touched, phase);
                if (!(worst.over > 0.0f)) break;
                const glm::vec3 hip = heldAt(worst.hip, worst.alpha, step, alpha);
                const glm::vec2 in(hip.x - a.landed.x, hip.z - a.landed.z);
                const float length = glm::length(in);
                if (!(length > worst.over)) break;
                const glm::vec2 by = in * ((worst.over * 1.01f) / length);
                a.landed.x += by.x;
                a.landed.z += by.y;
            }
            a.landedYaw = 0.0f;
            a.event = FootAnchor::Event::Landed;
            a.eventPhase = touched - std::floor(touched);
            a.eventAlpha = alpha;
            const glm::vec3 now = heldAt(a.landed, alpha, step, 1.0f);
            a.target = glm::vec3(now.x, clip[side].y, now.z);
            a.yaw = step.turn * (1.0f - alpha);
            a.down = stance;
            return true;
        };
        // A forced step that landed (or ran out) by the last tick is over: the clip's own stance or swing goes on from it.
        if (a.stepping && (!locked || a.event == FootAnchor::Event::Landed || phaseSince(from, a.liftPhase) >= a.liftSpan)) {
            a.stepping = false;
            a.lift = glm::vec3(0.0f);
            a.liftYaw = 0.0f;
            a.liftSpan = 0.0f;
        }
        a.previous = a.target;
        a.previousYaw = a.yaw;
        a.previousPhase = from;
        a.event = FootAnchor::Event::None;
        a.offPhase = -1.0f;
        a.stepByShare = false;
        a.stepTickFrom = sameClip ? from : -1.0f;
        if (a.stepping) {
            // The place it left stays put in the world through this tick too.
            a.stepFrom = a.stepFromEnd;
            a.stepYaw = a.stepYawEnd;
            a.stepFromEnd = heldAt(a.stepFrom, 0.0f, step, 1.0f);
            a.stepYawEnd = a.stepYaw + step.turn;
            if (!sameClip) {
                // A clip change mid-step: the step goes on from the share it had taken, on the new clip's swing.
                const float done = stepProgress(a, from);
                a.liftSpan = stepSpan(track, side);
                a.liftPhase = phase - done * a.liftSpan;
                a.liftPhase -= std::floor(a.liftPhase);
                a.stepLandY = track.sample(a.liftPhase + a.liftSpan, gain)[side].y;
            }
            a.held = false;
            if (!landStep(a)) {
                // In the air (or, past its end, already in the clip's own swing).
                a.target = stepTarget(a, track, side, gain, step, a.stepTickFrom, phase, 1.0f, a.yaw);
                a.down = false;
            }
            a.offset = a.target - clip[side];
            a.phase = phase;
            continue;
        }
        // A foot that stays down through the tick (or across a clip change) stays put.
        a.held = locked && (sameClip ? wasDown && stance && stanceBoundary(track, from, phase, side, false) < 0.0f : stance);
        if (!locked) { a.lift = glm::vec3(0.0f); a.liftYaw = 0.0f; a.liftSpan = 0.0f; }
        else if (!sameClip && !stance) {
            // A clip change mid-swing: shed from where the foot is now, against the new clip.
            a.lift = kept - clip[side];
            a.lift.y = 0.0f;
            a.liftYaw = a.yaw;
            a.liftPhase = phase;
            a.liftSpan = track.untilTouchdown(phase, side);
        } else if (sameClip && wasDown && !a.held) {
            // Toe-off inside the tick: held up to it, then the swing sheds the offset it had there.
            const float at = stanceBoundary(track, from, phase, side, false);
            const float alpha = at < 0.0f ? 0.0f : share(at);
            const float lifted = at < 0.0f ? from : at;
            a.lift = heldAt(a.previous, 0.0f, step, alpha) - track.sample(lifted, gain)[side];
            a.lift.y = 0.0f;
            a.liftYaw = a.previousYaw + step.turn * alpha;
            a.liftPhase = lifted;
            a.liftSpan = track.untilTouchdown(lifted, side);
            a.event = FootAnchor::Event::Lifted;
            a.eventPhase = lifted;
            a.eventAlpha = alpha;
        }
        if (a.held) {
            a.target = glm::vec3(kept.x, clip[side].y, kept.z);
            a.yaw += step.turn;
        } else if (locked && sameClip && stance) {
            // Touchdown inside the tick (after any toe-off): planted where the swing put it, held from there.
            // No touchdown inside the tick: the stance began while the foot was still on a forced step, so it is down from
            // the tick's start.
            const float at = stanceBoundary(track, a.event == FootAnchor::Event::Lifted ? a.eventPhase : from, phase, side, true);
            const float touched = at < 0.0f ? from : at, alpha = share(touched);
            const float carry = swingCarry(a, touched);
            a.landed = track.sample(touched, gain)[side] + a.lift * carry;
            a.landedYaw = a.liftYaw * carry;
            a.event = FootAnchor::Event::Landed;
            a.eventPhase = touched;
            a.eventAlpha = alpha;
            const glm::vec3 now = heldAt(a.landed, alpha, step, 1.0f);
            a.target = glm::vec3(now.x, clip[side].y, now.z);
            a.yaw = a.landedYaw + step.turn * (1.0f - alpha);
        } else if (const float touch = !(locked && sameClip && !wasDown) ? -1.0f
                                       : track.stanceAt(from, side) ? from : stanceBoundary(track, from, phase, side, true),
                   off = touch < 0.0f ? -1.0f : stanceBoundary(track, touch, phase, side, false); off >= 0.0f) {
            // A whole stance inside the tick (or the rest of one that began while the foot was on a forced step): planted
            // where the swing put it, held to its toe-off, then a swing that sheds the offset it had there.
            const float carry = swingCarry(a, touch);
            a.approach = {a.lift, a.liftYaw, a.liftPhase, a.liftSpan};
            a.landed = track.sample(touch, gain)[side] + a.lift * carry;
            a.landedYaw = a.liftYaw * carry;
            a.event = FootAnchor::Event::Landed;
            a.eventPhase = touch;
            a.eventAlpha = share(touch);
            a.offPhase = off;
            a.offAlpha = share(off);
            a.lift = heldAt(a.landed, a.eventAlpha, step, a.offAlpha) - track.sample(off, gain)[side];
            a.lift.y = 0.0f;
            a.liftYaw = a.landedYaw + step.turn * (a.offAlpha - a.eventAlpha);
            a.liftPhase = off;
            a.liftSpan = track.untilTouchdown(off, side);
            const float shed = swingCarry(a, phase);
            a.target = clip[side] + a.lift * shed;
            a.yaw = a.liftYaw * shed;
        } else {
            const float carry = swingCarry(a, phase);
            a.target = clip[side] + a.lift * carry;
            a.yaw = a.liftYaw * carry;
        }
        a.down = stance;
        // A foot the body would carry out of its leg's reach while it is down in this tick (held to the tick's end, held
        // up to a toe-off, or landed and held from a touchdown), or turn past kStepYaw over, steps instead of being dragged
        // or twisted: it lifts at the tick's start. Across a clip change it lifts from the tick's start too.
        // And ahead of the tick, the body going on as in this tick, up to the foot's own toe-off.
        const auto ahead = [&](const glm::vec3& place, float placeAlpha) {
            if (!(span > 1e-6f) || !(travel > 0.0f)) return false;
            constexpr int kChecks = 4;
            const float off = stanceBoundary(track, phase, phase + kStepLead * stepSpan(track, side), side, false);
            const float length = off >= 0.0f ? phaseSince(off, phase) : kStepLead * stepSpan(track, side);
            for (int k = 1; k <= kChecks; ++k) {
                const float at = phase + length * k / kChecks;
                const glm::vec3 held = heldAt(place, placeAlpha, step, 1.0f + track.travelBetween(phase, at) / travel);
                if (track.outsideReach(glm::vec3(held.x, track.sample(at, gain)[side].y, held.z), at, side) > 0.0f) return true;
            }
            return false;
        };
        bool forced = false;
        if (a.held) {
            forced = std::abs(a.yaw) > kStepYaw ||
                     (sameClip ? outside(a.previous, 0.0f, from, phase) || ahead(a.previous, 0.0f)
                               : track.outsideReach(a.target, phase, side) > 0.0f);
        } else if (locked && sameClip && a.event == FootAnchor::Event::Lifted) {
            forced = outside(a.previous, 0.0f, from, a.eventPhase);
        } else if (locked && sameClip && a.event == FootAnchor::Event::Landed) {
            forced = outside(a.landed, a.eventAlpha, a.eventPhase, a.offPhase >= 0.0f ? a.offPhase : phase) ||
                     (a.offPhase < 0.0f && ahead(a.landed, a.eventAlpha));
        }
        if (forced) {
            a.offPhase = -1.0f;
            if (sameClip) {
                startStep(a, track, side, a.previous, a.previousYaw, from, gain, step);
                a.held = false;
                a.event = FootAnchor::Event::Lifted;
                a.eventPhase = from;
                a.eventAlpha = 0.0f;
                a.target = stepTarget(a, track, side, gain, step, from, phase, 1.0f, a.yaw);
                a.down = false;
                landStep(a);   // a step shorter than the tick lands in it
            } else {
                // Across a clip change it lifts from the tick's start rather than be dragged through the tick, rising
                // and starting across over the tick's draws.
                startStep(a, track, side, a.previous, a.previousYaw, phase - 2.0f * kStepRise * stepSpan(track, side), gain,
                          step);
                a.stepByShare = true;
                a.held = false;
                a.event = FootAnchor::Event::None;
                a.target = stepTarget(a, track, side, gain, step, -1.0f, phase, 1.0f, a.yaw);
                a.down = false;
            }
        }
        a.offset = a.target - clip[side];
        a.phase = phase;
    }
}

// The draw, `alpha` of the way from the last tick to this one at clip `phase`: a planted foot is carried by that share
// of the tick's travel and turn, exactly as the body is drawn; a lifted foot is the clip's target plus what it still
// carries of its toe-off offset.
inline void anchorTargets(const std::array<FootAnchor, 2>& feet, const AnchorStep& step, const PlantTrack& track,
                          float phase, float gain, float alpha, std::array<glm::vec3, 2>& targets,
                          std::array<glm::quat, 2>& rotations) {
    const auto clip = track.sample(phase, gain);
    rotations = track.sampleRotations(phase);
    for (int side = 0; side < 2; ++side) {
        const FootAnchor& a = feet[side];
        const float since = phaseSince(phase, a.previousPhase);
        const bool beforeEvent = since < phaseSince(a.eventPhase, a.previousPhase);
        const bool brief = a.event == FootAnchor::Event::Landed && a.offPhase >= 0.0f;
        float yaw;
        glm::vec3 at;
        bool planted = true;
        if (a.held || (a.event == FootAnchor::Event::Lifted && beforeEvent)) {
            at = heldAt(a.previous, 0.0f, step, alpha);
            yaw = a.previousYaw + step.turn * alpha;
        } else if (a.event == FootAnchor::Event::Landed && !beforeEvent &&
                   !(brief && since >= phaseSince(a.offPhase, a.previousPhase))) {
            at = heldAt(a.landed, a.eventAlpha, step, alpha);
            yaw = a.landedYaw + step.turn * (alpha - a.eventAlpha);
        } else {
            // Before a brief stance's touchdown the foot is still on the swing that brought it there.
            const auto& swing = brief && beforeEvent ? a.approach : FootAnchor::Swing{a.lift, a.liftYaw, a.liftPhase, a.liftSpan};
            const float carry = swingCarry(swing.phase, swing.span, phase);
            at = clip[side] + swing.lift * carry;
            yaw = swing.yaw * carry;
            planted = false;
            if (a.stepping) {
                // A forced step rises to the clip's own swing height (scaled to the step) on an arc that leaves the
                // ground at once, and takes the clip's swing pose on the way.
                const float stepPhase = a.stepByShare ? a.liftPhase + alpha * phaseSince(phase, a.liftPhase) : phase;
                at = stepTarget(a, track, side, gain, step, a.stepByShare ? -1.0f : a.stepTickFrom, stepPhase, alpha, yaw);
                const float t = stepProgress(a, stepPhase);
                at.y += a.stepHeight * track.swingPeak[side] * std::sin(t * 3.14159265f);
                if (track.swingSpan[side] > 0.0f) {
                    const glm::quat swing = track.sampleRotations(track.toeOff[side] + t * track.swingSpan[side])[side];
                    rotations[side] = glm::slerp(rotations[side], swing, std::sin(t * 3.14159265f));
                }
            }
        }
        targets[side] = planted ? glm::vec3(at.x, clip[side].y, at.z) : at;
        rotations[side] = glm::angleAxis(yaw * (3.14159265f / 180.0f), glm::vec3(0, 1, 0)) * rotations[side];
    }
}

// Phase at which a locomotion track takes over from a clip whose ankles are at `feet` (clip units, the body's frame): a
// foot the track has down continues a stance that already passes where that foot is, so no planted foot is dragged to the
// clip's own stance, and a foot it has up continues a swing. A contact the track disagrees with costs a step. -1: no track.
inline float adoptionPhase(const PlantTrack& track, const std::array<glm::vec3, 2>& feet) {
    const int n = static_cast<int>(track.feet.size());
    if (n < 2 || track.contact.empty()) return -1.0f;
    float step = 0.0f, lift = 0.0f, low = std::min(feet[0].y, feet[1].y);
    for (int f = 0; f < n; ++f) for (int side = 0; side < 2; ++side) {
        step = std::max(step, std::abs(track.feet[f][side].z - track.feet[0][side].z) +
                            std::abs(track.feet[f][side].x - track.feet[0][side].x));
        low = std::min(low, track.feet[f][side].y);
        lift = std::max(lift, track.feet[f][side].y);
    }
    lift -= low;
    std::array<bool, 2> resting{true, true};
    for (int side = 0; side < 2; ++side) resting[side] = feet[side].y - low < 0.25f * lift;
    float best = 1e30f, phase = -1.0f;
    for (int f = 0; f < n; ++f) {
        float cost = 0.0f;
        for (int side = 0; side < 2; ++side) {
            const bool down = track.contact[f][side] && track.contact[(f + 1) % n][side];
            const glm::vec2 delta(track.feet[f][side].x - feet[side].x, track.feet[f][side].z - feet[side].z);
            cost += down == resting[side] ? glm::length(delta) : std::max(step, 1e-3f);
        }
        const bool cheaper = cost < best;
        if (cheaper) { best = cost; phase = (f + 0.5f) / n; }
    }
    return phase;
}

inline PlantTrack buildPlants(const Rig& rig, const std::vector<std::vector<glm::mat4>>& poses,
                              std::vector<float>& distance, bool reverse, bool refineDistance = true) {
    PlantTrack track;
    if (poses.size() < 3 || poses.size() != distance.size() ||
        rig.legs[0].sole.empty() || rig.legs[1].sole.empty()) return track;
    const int n = static_cast<int>(poses.size()) - 1;
    track.feet.resize(n); track.contact.resize(n); track.rotations.resize(n);
    track.direction = reverse ? -1.0f : 1.0f;
    std::vector<std::array<glm::vec3, 2>> original(n);
    std::vector<std::array<float, 2>> height(n);
    const float direction = reverse ? -1.0f : 1.0f;
    for (int f = 0; f < n; ++f) {
        auto pose = poses[f]; solve(rig, pose);
        for (int side = 0; side < 2; ++side) {
            original[f][side] = glm::vec3(pose[rig.legs[side].foot][3]);
            track.rotations[f][side] = columnQuaternion(pose[rig.legs[side].foot]);
            height[f][side] = 1e30f;
            for (const auto& p : rig.legs[side].sole)
                height[f][side] = std::min(height[f][side], (poses[f][p.bone] * glm::vec4(p.local, 1)).y);
        }
    }
    for (int side = 0; side < 2; ++side) {
        const auto& leg = rig.legs[side];
        float floor = height[0][side], ceiling = floor;
        for (int f = 1; f < n; ++f) {
            floor = std::min(floor, height[f][side]);
            ceiling = std::max(ceiling, height[f][side]);
        }
        const float band = std::max((ceiling - floor) * .2f,
            glm::length(glm::vec3(poses[0][leg.thigh][3]) - glm::vec3(poses[0][leg.foot][3])) * .02f);
        // Each foot has its own contact height: comparing the two feet mistakes
        // the lower foot in a run's flight phase for a planted foot.
        for (int f = 0; f < n; ++f) {
            const int next = (f + 1) % n;
            track.contact[f][side] = height[f][side] <= floor + band &&
                direction * (poses[next][leg.foot][3].z - poses[f][leg.foot][3].z) < 0;
        }
        bool stance = false;
        float stanceTravel = 0;
        for (int f = 0; f < n; ++f)
            if (track.contact[f][side] && track.contact[(f + 1) % n][side]) {
                stance |= track.contact[(f + 2) % n][side];
                stanceTravel += distance[f + 1] - distance[f];
            }
        // Some runs move the ankle forward at touchdown, or compress the low
        // interval into a distance plateau. Widen touchdown per foot in that case.
        if (!stance || stanceTravel < distance.back() * .05f)
            for (int f = 0; f < n; ++f)
                track.contact[f][side] = height[f][side] <= floor + std::max(band, (ceiling - floor) * .35f);
        // A motionless foot has no distinct stance boundary to anchor a cycle.
        bool swing = false;
        for (int f = 0; f < n; ++f) swing |= !track.contact[f][side];
        if (!swing)
            for (int f = 0; f < n; ++f) track.contact[f][side] = false;
    }
    // The existing curve used ungrounded ankles; match the feet that actually draw.
    const auto authoredDistance = distance;
    if (refineDistance) distance[0] = 0;
    for (int f = 0; refineDistance && f < n; ++f) {
        float travel = 0; int contacts = 0;
        for (int side = 0; side < 2; ++side)
            if (track.contact[f][side] && track.contact[(f + 1) % n][side]) {
                travel += std::max(0.0f, direction * (original[f][side].z - original[(f + 1) % n][side].z));
                ++contacts;
            }
        distance[f + 1] = distance[f] + std::max(1e-5f, contacts ? travel / contacts : authoredDistance[f + 1] - authoredDistance[f]);
    }
    // Toe-off rolls the ankle without moving the sole: a near-zero step lets the
    // distance-driven clock race through those frames, so keep each step a share of the mean.
    if (refineDistance && n > 0) {
        const float floorStep = .25f * distance[n] / n;
        float run = 0;
        for (int f = 0; f < n; ++f) {
            const float step = std::max(distance[f + 1] - distance[f], floorStep);
            distance[f] = run;
            run += step;
        }
        distance[n] = run;
    }
    const auto originalRotations = track.rotations;
    for (int side = 0; side < 2; ++side) {
        std::vector<glm::vec3> correction(3 * n);
        int boundary = 0;
        while (boundary < n && track.contact[boundary][side]) ++boundary;
        for (int f = boundary; f < boundary + n;) {
            if (!track.contact[f % n][side]) { ++f; continue; }
            int start = f;
            // A stance that runs past the clip's first frame ends at its own toe-off, not at the loop point.
            while (f < 2 * n && track.contact[f % n][side]) ++f;
            int end = f;
            const auto travel = [&](int frame) { return distance[frame % n] + (frame / n) * distance.back(); };
            glm::vec3 fixed;
            int anchor = start;
            // Choose a world-space anchor inside every stance frame's reachable
            // disc. Release at toe-off if the discs have no common intersection.
            for (; end > start; --end) {
                anchor = (start + end - 1) / 2;
                fixed = original[anchor % n][side];
                fixed.z += direction * travel(anchor);
                bool reachable = true;
                float worst = 0;
                int worstFrame = start;
                for (int pass = 0; pass <= 32; ++pass)
                for (int k = start; k < end; ++k) {
                    const auto& pose = poses[k % n];
                    const auto& leg = rig.legs[side];
                    glm::vec3 hip(pose[leg.thigh][3]);
                    const glm::vec3 knee(pose[leg.calf][3]), ankle(pose[leg.foot][3]);
                    const float reach = (glm::length(knee - hip) + glm::length(ankle - knee)) * .99999f;
                    const float dy = fixed.y - hip.y;
                    const float radius = std::sqrt(std::max(0.0f, reach * reach - dy * dy)) * .99f;
                    hip.z += direction * travel(k);
                    glm::vec3 delta(fixed.x - hip.x, 0, fixed.z - hip.z);
                    const float length = glm::length(delta);
                    if (pass == 32) {
                        reachable &= std::abs(dy) <= reach && length <= radius + 1e-5f;
                        const float excess = std::max(std::abs(dy) - reach, length - radius);
                        worstFrame = excess > worst ? k : worstFrame;
                        worst = std::max(worst, excess);
                        continue;
                    }
                    if (length > radius && length > 1e-6f) {
                        delta *= radius / length;
                        fixed.x = hip.x + delta.x; fixed.z = hip.z + delta.z;
                    }
                }
                if (reachable) break;
                if (worstFrame < (start + end) / 2) {
                    track.contact[start++ % n][side] = false;
                    ++end; // the loop removes the chosen leading frame instead
                    continue;
                }
                track.contact[(end - 1) % n][side] = false;
            }
            for (int k = start; k < end; ++k) {
                auto target = fixed;
                target.z -= direction * travel(k);
                for (int cycle = 0; cycle < 3; ++cycle) {
                    correction[k % n + cycle * n] = target - original[k % n][side];
                }
                track.rotations[k % n][side] = originalRotations[anchor % n][side];
            }
        }
        for (int f = n; f < 2 * n; ++f) {
            auto delta = correction[f];
            if (!track.contact[f % n][side]) {
                int before = f, after = f;
                while (before > 0 && !track.contact[before % n][side]) --before;
                while (after < 3 * n - 1 && !track.contact[after % n][side]) ++after;
                const auto edge = [n](int frames) {
                    const float t = std::clamp(1.0f - frames / std::max(1.0f, n * .1f), 0.0f, 1.0f);
                    return t * t * (3 - 2 * t);
                };
                delta = correction[before] * edge(f - before) + correction[after] * edge(after - f);
                track.rotations[f % n][side] = glm::slerp(originalRotations[f % n][side],
                    track.rotations[before % n][side], edge(f - before));
                track.rotations[f % n][side] = glm::slerp(track.rotations[f % n][side],
                    track.rotations[after % n][side], edge(after - f));
            }
            track.feet[f % n][side] = original[f % n][side] + delta;
        }
    }
    // Stride gain headroom: the largest gain at which every stance foot stays inside 95% of the leg's reach.
    for (int side = 0; side < 2; ++side) {
        float sum = 0;
        for (int f = 0; f < n; ++f) sum += poses[f][rig.legs[side].thigh][3].z;
        track.pivotZ[side] = sum / n;
    }
    if (n > 0) {
        float sum = 0;
        for (int side = 0; side < 2; ++side) {
            const auto& pose = poses[0];
            const auto& leg = rig.legs[side];
            sum += glm::length(glm::vec3(pose[leg.calf][3]) - glm::vec3(pose[leg.thigh][3])) +
                   glm::length(glm::vec3(pose[leg.foot][3]) - glm::vec3(pose[leg.calf][3]));
        }
        track.legLength = sum * 0.5f;
    }
    // The authored stance already sits inside the reach the planter allows (the anchor search keeps feet within 99% of
    // it), so no authored foot is rejected at gain 1: a stretched stance only has to stay within that same limit.
    for (float gain = 1.0f + 0.05f; gain <= kMaxStrideGain + 1e-4f; gain += 0.05f) {
        bool inside = true;
        for (int f = 0; f < n && inside; ++f)
            for (int side = 0; side < 2 && inside; ++side) {
                if (!track.contact[f][side]) continue;
                const auto& pose = poses[f];
                const auto& leg = rig.legs[side];
                const glm::vec3 hip(pose[leg.thigh][3]), foot = track.feet[f][side];
                const float reach = (glm::length(glm::vec3(pose[leg.calf][3]) - hip) +
                                     glm::length(glm::vec3(pose[leg.foot][3]) - glm::vec3(pose[leg.calf][3])));
                const float dy = foot.y - hip.y;
                const glm::vec2 offset(foot.x - hip.x, track.stretch(foot.z, side, gain) - hip.z);
                const float dist = std::sqrt(dy * dy + glm::dot(offset, offset));
                inside = dist <= reach * 0.99f;
            }
        if (!inside) break;
        track.maxGain = gain;
    }
    track.distance = distance;
    track.hips.resize(n);
    track.reach.resize(n);
    for (int f = 0; f < n; ++f)
        for (int side = 0; side < 2; ++side) {
            const auto& leg = rig.legs[side];
            const glm::vec3 hip(poses[f][leg.thigh][3]), knee(poses[f][leg.calf][3]), ankle(poses[f][leg.foot][3]);
            track.hips[f][side] = hip;
            track.reach[f][side] = glm::length(knee - hip) + glm::length(ankle - knee);
        }
    for (int side = 0; side < 2; ++side) {
        for (int f = 0; f < n; ++f)
            if (!track.stance(static_cast<size_t>(f), side) && track.stance(static_cast<size_t>(f + n - 1), side)) {
                track.toeOff[side] = static_cast<float>(f) / n;
                track.swingSpan[side] = track.untilTouchdown(track.toeOff[side], side);
                break;
            }
    }
    // How high the clip lifts a foot over the lowest it stands. Taken over the whole cycle and both feet: a run's contact
    // can split a stance and mark a sliver of it as the swing.
    float rise = 0.0f;
    for (int side = 0; side < 2; ++side) {
        float low = 1e30f, high = -1e30f;
        for (int f = 0; f < n; ++f) {
            low = std::min(low, track.feet[f][side].y);
            high = std::max(high, track.feet[f][side].y);
        }
        rise = std::max(rise, high - low);
    }
    track.swingPeak = {rise, rise};
    return track;
}
} // namespace mc2ground
