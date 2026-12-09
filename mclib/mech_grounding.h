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
    float stretch(float z, int side, float gain) const { return pivotZ[side] + gain * (z - pivotZ[side]); }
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
};
// One sim tick of the body: travel in the body's frame before the tick's turn (clip units), and the turn (yawBody sign).
struct AnchorStep { glm::vec3 travel{}; float turn = 0.0f; };

// How much of the toe-off offset a lifted foot still carries at `phase`: all of it up to toe-off, none from touchdown on.
inline float swingCarry(const FootAnchor& a, float phase) {
    // Measured forward from toe-off only: a swing can fill most of a cycle (over 80% of some run clips), and a window
    // reaching back before toe-off would wrap onto the touchdown and land the foot still carrying its offset.
    if (a.liftSpan <= 0.0f) return 0.0f;
    const float since = phaseSince(phase, a.liftPhase);
    if (since >= a.liftSpan) return 0.0f;
    const float t = 1.0f - since / a.liftSpan;
    return t * t * (3.0f - 2.0f * t);
}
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
// The body-frame place a foot held at `from` (at tick share `fromAlpha`) has at tick share `alpha` of the step.
inline glm::vec3 heldAt(const glm::vec3& from, float fromAlpha, const AnchorStep& step, float alpha) {
    return yawBody(from - step.travel * (alpha - fromAlpha), step.turn * (alpha - fromAlpha));
}

// The tick: `locked` says the lock ran at the last tick too (any locked clip), `sameClip` that the clip did not change.
// `start` (body frame, clip units): where the drawn pose has the feet at this tick, for a lock that begins now (from an
// unlocked clip): a foot in a stance is planted right there, a lifted one sheds the difference over its swing, so the
// lock takes over without a fade that would drag the feet.
inline void advanceAnchors(std::array<FootAnchor, 2>& feet, const PlantTrack& track, float phase, float gain,
                           const AnchorStep& step, bool locked, bool sameClip,
                           const std::array<glm::vec3, 2>* start = nullptr) {
    if (track.feet.empty() || track.contact.empty()) return;
    const auto clip = track.sample(phase, gain);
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
        a.previous = a.target;
        a.previousYaw = a.yaw;
        a.previousPhase = from;
        a.event = FootAnchor::Event::None;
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
            const float at = stanceBoundary(track, a.event == FootAnchor::Event::Lifted ? a.eventPhase : from, phase, side, true);
            const float touched = at < 0.0f ? phase : at, alpha = share(touched);
            const float carry = swingCarry(a, touched);
            a.landed = track.sample(touched, gain)[side] + a.lift * carry;
            a.landedYaw = a.liftYaw * carry;
            a.event = FootAnchor::Event::Landed;
            a.eventPhase = touched;
            a.eventAlpha = alpha;
            const glm::vec3 now = heldAt(a.landed, alpha, step, 1.0f);
            a.target = glm::vec3(now.x, clip[side].y, now.z);
            a.yaw = a.landedYaw + step.turn * (1.0f - alpha);
        } else {
            const float carry = swingCarry(a, phase);
            a.target = clip[side] + a.lift * carry;
            a.yaw = a.liftYaw * carry;
        }
        a.offset = a.target - clip[side];
        a.down = stance;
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
        const bool beforeEvent = phaseSince(phase, a.previousPhase) < phaseSince(a.eventPhase, a.previousPhase);
        float yaw;
        glm::vec3 at;
        bool planted = true;
        if (a.held || (a.event == FootAnchor::Event::Lifted && beforeEvent)) {
            at = heldAt(a.previous, 0.0f, step, alpha);
            yaw = a.previousYaw + step.turn * alpha;
        } else if (a.event == FootAnchor::Event::Landed && !beforeEvent) {
            at = heldAt(a.landed, a.eventAlpha, step, alpha);
            yaw = a.landedYaw + step.turn * (alpha - a.eventAlpha);
        } else {
            const float carry = swingCarry(a, phase);
            at = clip[side] + a.lift * carry;
            yaw = a.liftYaw * carry;
            planted = false;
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
    return track;
}
} // namespace mc2ground
