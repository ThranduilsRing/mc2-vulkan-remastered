#ifndef MECH_CLIP_STATE_H
#define MECH_CLIP_STATE_H
// BT2018-FIRST-CLASS P9: imported-mech clip state machine (pure, doctest-covered by
// tests/unit/test_mech_clip_state.cpp).
//
// Maps the stock gesture state (mech3d.h Gesture* ids, already driven by the simulation)
// plus the actor's measured ground speed to the BT2018 clip the RENDER pose plays. It is a
// one-way read of simulation state: nothing here is fed back into movement, firing or
// collision, so render poses can never steer gameplay (the R1 fixed-tick rule).
//
// Semantics fixed versus the 1C selector:
//   * get-up (Rollover/GetUp) plays atlas_downedGetup, not the knockdown;
//   * falls, hits, get-ups, deaths and jump start/land are ONE-SHOT: they play once and
//     hold their last frame instead of looping;
//   * prone holds atlas_downedIdle (alive) or atlas_deathIdle (destroyed);
//   * the destroyed fall plays atlas_deathKnockdown;
//   * limps use the directional limp clips;
//   * a jump is start (once) -> airborne idle (loop) -> land (once) on leaving the gesture;
//   * locomotion clips play at the rate that matches the measured stride to the actor's
//     actual speed, so planted feet stop sliding.

#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <string_view>
#include <vector>
#include <map>
#include <optional>
#include <span>
#include <string>

namespace mc2clip {

struct StrideMeasurement {
    float estimate = 0, planted = 0;
    float speed() const {
        // Running stance is shorter than half a cycle: 2R/T is not its speed cap.
        // Allow contact down to a quarter cycle; reject non-contact joint motion.
        return planted >= 0.5f * estimate && planted <= 2.0f * estimate ? planted : estimate;
    }
};

struct DistanceCurve {
    float duration = 0;
    std::vector<float> distance;
    bool valid() const {
        if (!std::isfinite(duration) || duration <= 0 || distance.size() < 2 || distance.front() != 0) return false;
        for (size_t i = 1; i < distance.size(); ++i)
            if (!std::isfinite(distance[i]) || distance[i] <= distance[i - 1]) return false;
        return true;
    }
    float advance(float clipSec, float moved) const {
        if (moved <= 0) return clipSec;
        const float frame = std::fmod(std::max(clipSec, 0.0f), duration) / duration * (distance.size() - 1);
        const size_t i = std::min(static_cast<size_t>(frame), distance.size() - 2);
        const float d = std::fmod(distance[i] + (distance[i + 1] - distance[i]) * (frame - i) + moved, distance.back());
        const auto hi = std::upper_bound(distance.begin(), distance.end(), d);
        const size_t j = std::min(static_cast<size_t>(hi - distance.begin()), distance.size() - 1);
        return (j - 1 + (d - distance[j - 1]) / (distance[j] - distance[j - 1])) * duration / (distance.size() - 1);
    }
    float advanceWorld(float clipSec, float moved, float modelScale) const {
        return modelScale > 0 ? advance(clipSec, moved / modelScale) : clipSec;
    }
    // Share of the cycle's samples with next to no foot travel (a clip that pauses its feet mid-cycle).
    float holdFraction() const {
        if (distance.size() < 2) return 0.0f;
        const float mean = distance.back() / static_cast<float>(distance.size() - 1);
        int held = 0;
        for (size_t i = 1; i < distance.size(); ++i) held += distance[i] - distance[i - 1] < 0.05f * mean;
        return static_cast<float>(held) / static_cast<float>(distance.size() - 1);
    }
};

// Render-only stride gain. Planting the feet to a gesture speed the clip was not authored for forces the cycle rate up
// (cycles per second = world speed / world stride per cycle); imported light mechs reached 4-10 Hz and shuffled. The
// draw lengthens the stride (the foot targets and the distance the clock covers per cycle) until the cadence is at most
// the target, within the leg's reach (maxGain, mc2ground::PlantTrack). Gain is never below 1: slow mechs keep their
// natural stride. The sim's speed is untouched.
inline constexpr float kTargetCadenceHz = 1.4f;
inline float strideGain(float declaredWorldSpeed, float cycleWorld, float maxGain, float targetHz = kTargetCadenceHz) {
    if (!(declaredWorldSpeed > 0) || !(cycleWorld > 0) || !(maxGain > 1.0f) || !(targetHz > 0)) return 1.0f;
    return std::clamp(declaredWorldSpeed / (targetHz * cycleWorld), 1.0f, maxGain);
}
// Hold-heavy forward clips (>= this share of cycle samples with no foot travel) lose to a clip that keeps moving.
inline constexpr float kHoldClipLimit = 0.15f;

// Root travel for a pack built before the pack tool wrote distanceCurves (the installed
// MW5 packs): cumulative ground travel per 30 Hz sample along the declared +Z forward axis,
// in source metres. Each sample takes its backward mid-stance foot; flight and toe-off take
// the largest backward sweep. Same rule as tools/mw5_mechs/parity.py distance_curves.
template<class Point>
inline DistanceCurve footTravelCurve(const std::vector<std::array<Point, 2>>& feet, float duration, bool reverse) {
    DistanceCurve curve;
    curve.duration = duration;
    if (feet.size() < 2 || !(duration > 0)) return curve;
    float lo[2] = {feet[0][0].z, feet[0][1].z}, hi[2] = {lo[0], lo[1]};
    for (const auto& f : feet)
        for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], f[k].z); hi[k] = std::max(hi[k], f[k].z); }
    const float direction = reverse ? 1.0f : -1.0f;
    curve.distance.push_back(0.0f);
    for (size_t f = 1; f < feet.size(); ++f) {
        float travel = 0, planted = 0;
        int contacts = 0;
        for (int k = 0; k < 2; ++k) {
            const float p = feet[f - 1][k].z, q = feet[f][k].z, delta = (q - p) * direction;
            const float band = hi[k] - lo[k], mid = (p + q) * .5f;
            travel = std::max(travel, delta);
            if (delta > 0 && lo[k] + .25f * band < mid && mid < lo[k] + .75f * band) { planted += delta; ++contacts; }
        }
        const float step = contacts ? planted / contacts : travel;
        const float least = 1e-5f * (curve.distance.back() > 1.0f ? curve.distance.back() : 1.0f);
        curve.distance.push_back(curve.distance.back() + (step > least ? step : least));
    }
    return curve;
}

// Samples are unscaled Y-up joint globals at 30 Hz, before the GPU axis conversion.
template<class Point>
StrideMeasurement measureStride(const std::vector<Point> (&feet)[2], float duration) {
    StrideMeasurement result;
    if (duration <= 0 || feet[0].size() < 3 || feet[0].size() != feet[1].size()) return result;
    float ranges[2] = {};
    for (const auto& foot : feet) {
        float lo[2] = {foot[0].x, foot[0].z}, hi[2] = {lo[0], lo[1]};
        for (const auto& p : foot) {
            lo[0] = std::min(lo[0], p.x); hi[0] = std::max(hi[0], p.x);
            lo[1] = std::min(lo[1], p.z); hi[1] = std::max(hi[1], p.z);
        }
        result.estimate += std::max(hi[0] - lo[0], hi[1] - lo[1]) / duration;
        for (int axis = 0; axis < 2; ++axis) ranges[axis] += hi[axis] - lo[axis];
    }
    float displacement[2] = {};
    int samples[2] = {};
    for (size_t f = 1; f < feet[0].size(); ++f) {
        for (int k = 0; k < 2; ++k) {
            if (feet[k][f - 1].y >= feet[1 - k][f - 1].y || feet[k][f].y >= feet[1 - k][f].y) continue;
            const float delta = ranges[0] > ranges[1] ? feet[k][f].x - feet[k][f - 1].x
                                                     : feet[k][f].z - feet[k][f - 1].z;
            const int direction = delta < 0 ? 0 : 1;
            if (delta == 0) continue;
            displacement[direction] += std::abs(delta);
            ++samples[direction];
        }
    }
    // The dominant stance direction is backwards (also handles reverse clips).
    const int backward = displacement[0] >= displacement[1] ? 0 : 1;
    if (samples[backward]) result.planted = displacement[backward] * 30.0f / samples[backward];
    return result;
}

enum class Mode : int { Loop = 0, Once = 1 };

struct Choice {
    const char* clip = "atlas_moveCoreIdle";
    Mode mode = Mode::Loop;
    bool locomotion = false;   // stride-matched playback rate
    bool immediate = false;    // switch now (events), instead of the locomotion debounce
};

// Per-actor memory the selector needs across frames (lives in the importer's ActorAnimState).
struct Phase {
    int prevGesture = -1;
    bool jumpStarted = false;   // start clip already chosen for the current jump
    bool landing = false;       // land clip owed after the jump gesture ended
};

inline constexpr int kGesturePark = 0, kGestureStandToPark = 5, kGestureParkToStand = 1,
                     kGestureWalk = 4, kGestureRun = 7, kGestureReverse = 9, kGestureLimpLeft = 11,
                     kGestureLimpRight = 12, kGestureFallBackward = 14, kGestureFallForward = 15,
                     kGestureHitFront = 16, kGestureHitBack = 17, kGestureHitLeft = 18, kGestureHitRight = 19,
                     kGestureJump = 20, kGestureRollover = 21, kGestureGetUp = 22,
                     kGestureFallenForward = 23, kGestureFallenBackward = 24;

// Clip names are string literals, so the view's data() stays valid for the Choice's lifetime.
inline Choice once(std::string_view c) { Choice ch; ch.clip = c.data(); ch.mode = Mode::Once; ch.immediate = true; return ch; }
inline Choice loop(std::string_view c, bool loco = false) { Choice ch; ch.clip = c.data(); ch.locomotion = loco; return ch; }

// Missing mission bindings keep the actor's current clip, including its clock.
template<class HasClip>
std::string_view resolveClip(std::string_view requested, std::string_view active, HasClip hasClip) {
    if (!hasClip(requested) && requested.substr(0, 14) == "atlas_shutdown" && hasClip("atlas_moveCoreIdle"))
        return "atlas_moveCoreIdle";
    return hasClip(requested) ? requested : active;
}

// BT2018's base idle is a static ready pose. Its authored flavor clip moves and loops;
// MW5 packs have no such clip and retain their native Stand binding.
template<class HasClip>
std::string_view standingClip(std::string_view requested, HasClip hasClip) {
    return requested == "atlas_moveCoreIdle" && hasClip("atlas_moveCoreIdleFlavor1")
        ? "atlas_moveCoreIdleFlavor1" : requested;
}

template<class HasClip>
std::string_view previewClip(std::string_view showcase, std::string_view first, HasClip hasClip) {
    // A preview actor never leaves gesture 0 (Park = the crouched atlas_shutdownIdle), so the gesture must not pick its clip:
    // a pack without clips.showcase (the owner's v0.4 Marauder) showed the powered-down pose. Default = the idle clip: the
    // Atlas-authored walk pitches pelvis +7 and Spine2 +13 deg forward (nose-down on the Marauder); idle stays within 1 deg of bind.
    for (auto name : {showcase, std::string_view("atlas_moveCoreIdle"), std::string_view("atlas_moveCoreWalkFwd"), first})
        if (!name.empty() && hasClip(name)) return standingClip(name, hasClip);
    return {};
}

// Preview poses bypass the simulation-to-draw copy, so publish on each sampled tick.
template<class PublishGpu, class PublishCpu>
void publishPreviewPose(bool preview, bool gpuMode, PublishGpu publishGpu, PublishCpu publishCpu) {
    if (!preview) return;
    if (gpuMode) publishGpu();
    else publishCpu();
}

// activeClipFinished: the currently playing Once clip reached its end (drives jump start ->
// airborne and land -> locomotion). destroyed: the mech is dead (death clips instead of knockdowns).
inline Choice select(int gesture, float speed, float turnRate, int turnStreak, bool destroyed,
                     bool activeClipFinished, const char* activeClip, Phase& ph) {
    const int prev = ph.prevGesture;
    ph.prevGesture = gesture;
    if (destroyed && gesture != kGestureFallBackward && gesture != kGestureFallForward) {
        ph.jumpStarted = ph.landing = false;
        Choice c = loop("atlas_deathIdle"); c.immediate = true; return c;
    }
    if (gesture != kGestureJump) {
        if (prev == kGestureJump && ph.jumpStarted) ph.landing = true;
        ph.jumpStarted = false;
    }
    switch (gesture) {
        case kGesturePark: {
            ph.landing = false;
            Choice c = loop("atlas_shutdownIdle"); c.immediate = true; return c;
        }
        case kGestureStandToPark: return once("atlas_shutdownPwroff");
        case kGestureParkToStand: return once("atlas_shutdownPwron");
        case kGestureHitFront: return once("atlas_hitReactLgtFwd");
        case kGestureHitBack:  return once("atlas_hitReactLgtBwd");
        case kGestureHitLeft:  return once("atlas_hitReactLgtLeft");
        case kGestureHitRight: return once("atlas_hitReactLgtRight");
        case kGestureFallBackward:
        case kGestureFallForward:
            return once(destroyed ? "atlas_deathKnockdown" : "atlas_hitReactKnockdownInpl");
        case kGestureFallenForward:
        case kGestureFallenBackward: {
            Choice c = loop(destroyed ? "atlas_deathIdle" : "atlas_downedIdle");
            c.immediate = true;
            return c;
        }
        case kGestureRollover:
        case kGestureGetUp:
            return once("atlas_downedGetup");
        case kGestureLimpLeft:  if (speed > 1.0f) return loop("atlas_moveCoreWalkLimpFwdLeft", true); break;
        case kGestureLimpRight: if (speed > 1.0f) return loop("atlas_moveCoreWalkLimpFwdRight", true); break;
        case kGestureJump: {
            ph.landing = false;
            const bool inStart = activeClip && std::strcmp(activeClip, "atlas_moveJumpUpStart") == 0;
            if (!ph.jumpStarted) { ph.jumpStarted = true; return once("atlas_moveJumpUpStart"); }
            if (inStart && !activeClipFinished) return once("atlas_moveJumpUpStart");
            Choice c = loop("atlas_moveJumpUpIdle");
            c.immediate = true;
            return c;
        }
        default: break;
    }
    if (ph.landing) {
        const bool inLand = activeClip && std::strcmp(activeClip, "atlas_moveJumpDownLand") == 0;
        if (speed <= 1.0f && (!inLand || !activeClipFinished)) return once("atlas_moveJumpDownLand");
        ph.landing = false;
    }
    const float MOVE_EPS = 1.0f;   // world units/sec
    const bool standing = (gesture != kGestureWalk && gesture != kGestureRun && gesture != kGestureReverse);
    if (standing && speed < MOVE_EPS && turnStreak >= 3)
        return loop(turnRate > 0.0f ? "atlas_moveCoreTurnLeftIdle" : "atlas_moveCoreTurnRightIdle");
    if (speed <= MOVE_EPS) {
        Choice c = loop("atlas_moveCoreIdle"); c.immediate = true; return c;
    }
    switch (gesture) {
        case kGestureRun:     return loop("atlas_moveCoreRunFwd", true);
        case kGestureReverse: return loop("atlas_moveCoreWalkBwd", true);
        case kGestureWalk:    return loop("atlas_moveCoreWalkFwd", true);
        default: return speed > MOVE_EPS ? loop("atlas_moveCoreWalkFwd", true) : loop("atlas_moveCoreIdle");
    }
}

inline float onceRate(std::string_view clip, float duration, float gestureFrames, float gestureRate) {
    if (clip == "atlas_moveJumpDownLand") return 2.0f;
    if (duration <= 0.0f || gestureFrames <= 0.0f || gestureRate <= 0.0f) return 1.0f;
    return std::clamp(duration * gestureRate / gestureFrames, 0.5f, 3.0f);
}

inline bool proneClip(std::string_view clip) {
    return clip.starts_with("atlas_downed") || clip.starts_with("atlas_death") ||
           clip == "atlas_hitReactKnockdownInpl";
}

// Package roles override the legacy BT clip convention, including explicit exclusions.
inline std::string_view groundingRole(const std::map<std::string, std::string>& roles, std::string_view clip) {
    for (const auto& [name, role] : roles)
        if (name == clip) return role;
    if (!roles.empty()) return "none";
    return proneClip(clip) ? "body" : clip.starts_with("atlas_moveCore") ? "feet" : "none";
}

// What a drawn actor showed last, as one comparable value: a carry asks whether it changed between two pictures. The clip names
// are copies, the actor's state outlives the scene's strings only by luck.
struct DrawKey {
    unsigned cut = 0;
    std::string a, b;
    bool backward = false, locomotion = false;
    std::string role;
    bool operator==(const DrawKey&) const = default;
};

// Whether the draw lift follows the pose's lowest point every frame instead of the static rest lift: fallen bodies, and
// walking clips of a rig whose legs the per-leg solver cannot resolve (it then leaves the authored root bob in, which
// floats the mech by up to a stride's height).
inline bool liftFollowsPose(std::string_view role, bool legsSolved) {
    return role == "body" || (role == "feet" && !legsSolved);
}

inline float fadeDuration(std::string_view previous, std::string_view next) {
    return proneClip(previous) || proneClip(next) ? 0.25f : 0.15f;
}

inline float advanceClipTime(float clipSec, float dt, float rate, float duration, Mode mode) {
    clipSec += dt * rate;
    if (duration > 0.0f) {
        if (mode == Mode::Once) return std::min(clipSec, duration);
        while (clipSec >= duration) clipSec -= duration;
    }
    return clipSec;
}

// Playback rate for a locomotion clip: the clip's measured planted-foot speed (world units/s
// at rate 1) against the actor's actual ground speed. The bounds only guard a stop or a
// teleport: the light chassis' run speed is 2.4-2.8x their clip's stride (assassin, locust,
// cicada, spider), so a 2x ceiling left their feet gliding. A clip without a measured stride plays at 1.
inline constexpr float kStrideRateMin = 0.1f, kStrideRateMax = 4.0f;
inline float strideRate(float actualSpeed, float clipStrideSpeed) {
    if (clipStrideSpeed <= 1e-3f) return 1.0f;
    return std::clamp(actualSpeed / clipStrideSpeed, kStrideRateMin, kStrideRateMax);
}

// Residual planted-foot drift (world units/s) left after rate matching.
inline float footDrift(float actualSpeed, float clipStrideSpeed) {
    const float r = strideRate(actualSpeed, clipStrideSpeed);
    const float d = actualSpeed - r * clipStrideSpeed;
    return d < 0.0f ? -d : d;
}

// A forward gesture plays the pack's forward clip nearest the gesture's declared speed (EndVel, world units/s). An MW5
// pack's WalkFwd is a slow amble (15 u/s for the Mad Cat) where MC2's walk gesture runs at 60 u/s, so it looped four
// times a second with planted feet taking a quarter stride. Only a clip within kNearestForwardRatio of that speed
// replaces the gesture's own; ties and clips without a measured speed keep it.
inline constexpr float kNearestForwardRatio = 1.5f;
template<class AuthoredSpeed>
inline std::string_view nearestForwardClip(std::string_view gestureClip, float declaredSpeed, AuthoredSpeed authoredSpeed) {
    const auto off = [&](std::string_view clip) {
        const float speed = authoredSpeed(clip);
        return speed > 1e-3f && declaredSpeed > 1e-3f ? std::fabs(std::log(declaredSpeed / speed)) : 1e30f;
    };
    std::string_view pick = gestureClip;
    float best = std::min(off(gestureClip), std::log(kNearestForwardRatio));
    for (std::string_view clip : {std::string_view("atlas_moveCoreWalkFwd"), std::string_view("atlas_moveCoreRunFwd"),
                                  std::string_view("atlas_moveCoreSprintFwd")})
        if (const float d = off(clip); d < best - 1e-3f) { best = d; pick = clip; }
    return pick;
}

// Cadence-band clip pick. A forward gesture plays the walk, run or sprint clip whose cadence (cycles per second =
// speed / stride-per-cycle, with the render stride gain applied) lands in that gait's natural band, scaled by leg length
// (short legs step quicker). The rate then follows from stride and speed alone, so the planted foot stays planted.
struct CadenceClip {
    std::string_view name;
    float cycleWorld = 0;   // ground travelled per cycle at gain 1 (world units)
    float maxGain = 1.0f;   // largest render stride gain the leg reaches
    bool hold = false;      // pauses its feet mid-cycle
};
struct CadenceBand { float lo, hi; };
inline constexpr CadenceBand kCadenceBands[3] = {{1.0f, 1.8f}, {1.4f, 2.6f}, {1.8f, 3.6f}};   // walk, run, sprint (Hz)
inline constexpr float kCadenceHysteresis = 0.2f;
inline constexpr float kReferenceLegMetres = 5.0f;
inline float cadenceLegScale(float legMetres) {
    return legMetres > 0 ? std::clamp(std::sqrt(kReferenceLegMetres / legMetres), 0.7f, 1.5f) : 1.0f;
}
inline float clipCadence(float speed, const CadenceClip& c) {
    if (!(speed > 0) || !(c.cycleWorld > 0)) return 0.0f;
    return speed / (c.cycleWorld * strideGain(speed, c.cycleWorld, c.maxGain));
}
// clips: walk, run, sprint in that order (cycleWorld <= 0 = absent). startGait: 0 walk gesture, 1 run gesture.
// Returns the index picked; none when no clip is usable. `current`: the clip playing now, if it is one of them.
inline std::optional<int> pickCadenceClip(std::span<const CadenceClip> clips, int startGait, float speed, float legScale,
                                          std::optional<int> current = std::nullopt) {
    const int count = static_cast<int>(clips.size());
    if (count <= 0 || !(speed > 0)) return std::nullopt;
    const auto usable = [&](int i) { return clips[i].cycleWorld > 0 && !clips[i].hold; };
    if (current && *current >= 0 && *current < count && usable(*current)) {
        const float hz = clipCadence(speed, clips[*current]);
        const CadenceBand b = kCadenceBands[std::min(*current, 2)];
        if (hz >= b.lo * legScale * (1 - kCadenceHysteresis) && hz <= b.hi * legScale * (1 + kCadenceHysteresis)) return current;
    }
    int last = -1;
    for (int i = std::clamp(startGait, 0, count - 1); i < count; ++i) {
        if (!usable(i)) continue;
        last = i;
        if (clipCadence(speed, clips[i]) <= kCadenceBands[std::min(i, 2)].hi * legScale) return i;
    }
    for (int i = 0; last < 0 && i < count; ++i) if (usable(i)) last = i;
    return last < 0 ? std::nullopt : std::optional<int>(last);
}

// Walk/run clips have different durations; preserve the planted leg on adoption.
inline float locomotionPhase(float clipSec, float oldDuration, float newDuration) {
    return oldDuration > 0 && newDuration > 0 ? std::fmod(clipSec / oldDuration, 1.0f) * newDuration : 0.0f;
}

// Presentation only: a locomotion loop drawn as its animator made it. `speed` is the clip's OWN ground speed (world units/s
// at rate 1, from the pack's ownSpeeds or measured from the standing foot); one loop is a full stride.
struct Cycle {
    std::string_view name;
    float seconds = 0, speed = 0, left = 0;   // left: the phase at which the left foot is furthest forward
    bool back = false;   // a forward clip played backward: a reverse gait
    bool bare = false;   // the clip has no pelvis motion: the draw sets the body down on its lowest sole
    bool same(const Cycle& c) const { return name == c.name && back == c.back; }
    float frame(float phase) const {
        const float p = (back ? -phase : phase) + left;
        return (p - std::floor(p)) * seconds * 30;
    }
    float stride() const { return speed * seconds; }
};
struct Gait {
    Cycle a, b;
    float weight = 0, hz = 0, slip = 0;   // slip: share of the ground speed the drawn clip does not cover
    bool same(const Gait& g) const { return a.same(g.a) && b.same(g.b); }
    float bare(float w) const { return std::lerp(float(a.bare), float(b.bare), w); }
};
// A clip within this ratio of the ground speed plays at rate = ratio, alone.
inline constexpr float kOwnRateLo = 0.8f, kOwnRateHi = 1.25f, kOwnRateMax = 1.6f, kOwnRateMin = 0.1f;

// The forward clip whose OWN speed is nearest the ground speed (log ratio); the clip playing now keeps its place unless
// another is better by the cadence hysteresis. Clips without a speed are never picked.
inline int nearestOwnClip(std::span<const Cycle> clips, float speed, int current = -1) {
    if (!(speed > 0)) return -1;
    const auto off = [&](int i) { return clips[i].speed > 1e-3f ? std::fabs(std::log(speed / clips[i].speed)) : 1e30f; };
    int best = -1;
    for (int i = 0; i < static_cast<int>(clips.size()); ++i)
        if (off(i) < 1e29f && (best < 0 || off(i) < off(best))) best = i;
    if (best >= 0 && current >= 0 && current < static_cast<int>(clips.size()) && off(current) < 1e29f &&
        off(current) <= off(best) + std::log(1.0f + kCadenceHysteresis))
        return current;
    return best;
}

// Rate = ground speed / the clip's own speed, inside 0.8-1.25 alone on the nearest clip. Outside it, where the speed lies
// between the nearest clip and its neighbour in speed, a blend of the two at one even clock. Above the fastest, the rate
// rises to 1.6 and the rest is slide (slip).
inline Gait fitGait(std::span<const Cycle> clips, int primary, float speed) {
    if (primary < 0 || primary >= static_cast<int>(clips.size()) || !(clips[primary].seconds > 0)) return {};
    const Cycle a = clips[primary];
    if (!(speed > 0 && a.speed > 0)) return {a, a, 0, 1 / a.seconds, 0};
    const float ratio = speed / a.speed;
    if (ratio < kOwnRateLo || ratio > kOwnRateHi) {
        int other = -1;
        for (int i = 0; i < static_cast<int>(clips.size()); ++i) {
            if (i == primary || !(clips[i].speed > 0) || !(clips[i].seconds > 0)) continue;
            const bool between = ratio > 1 ? clips[i].speed > a.speed && clips[i].speed >= speed
                                           : clips[i].speed < a.speed && clips[i].speed <= speed;
            if (between && (other < 0 || std::fabs(clips[i].speed - a.speed) < std::fabs(clips[other].speed - a.speed)))
                other = i;
        }
        if (other >= 0) {
            const Cycle& b = clips[other];
            const float w = std::clamp((speed - a.speed) / (b.speed - a.speed), 0.0f, 1.0f);
            return {a, b, w, speed / std::lerp(a.stride(), b.stride(), w), 0};
        }
    }
    const float rate = std::clamp(ratio, kOwnRateMin, kOwnRateMax);
    return {a, a, 0, rate / a.seconds, (speed - rate * a.speed) / speed};
}
// Between the loop as made and the solved pose (start, stop) the drawn bones pass over in this many seconds.
inline constexpr float kLoopFade = 0.2f;
struct DrawClock {
    Gait gait, old;
    float elapsed = 0, tickSec = 0, oldPhase = 0, lastWeight = 0;
    float oldStep = 0, fade = kLoopFade;   // after the loop was left: its phase step this tick, and the length of that fade
    // A cut in the middle of a blend keeps the pose that was drawn: the outgoing pose is `old` (the rest of its share), this
    // gait at its frozen phase and the solved pose. The three shares add up to 1.
    Gait under;
    float underPhase = 0, underShare = 0, underSolved = 0;
    float start = 0, step = 0;
    float phase(float alpha) const {
        const float p = start + step * alpha;
        return p - std::floor(p);
    }
    // The share of the gait playing now in the drawn loops, the outgoing pose has the rest; 1 once that blend is over.
    float gaitShare(float alpha) const {
        const float in = std::max((elapsed + tickSec * alpha) / .15f, 0.0f);
        return old.a.name.empty() || in >= 1 || 1 - underSolved < 1e-6f ? 1.0f : in / (1 - underSolved * (1 - in));
    }
    // The share of clips without pelvis motion in the outgoing pose and in the drawn loops: each counts by what is seen of it.
    float outgoingBare() const {
        const float loops = 1 - underSolved;
        return loops < 1e-6f ? 0.0f : ((loops - underShare) * old.bare(old.weight) + underShare * under.bare(under.weight)) / loops;
    }
    float drawnBare(float alpha) const {
        return std::lerp(outgoingBare(), gait.bare(std::lerp(lastWeight, gait.weight, alpha)), gaitShare(alpha));
    }
    float fadeShare(float alpha) const { return std::clamp((elapsed + tickSec * alpha) / fade, 0.0f, 1.0f); }
    // leave: seconds the loop takes to fade if this tick leaves it; moving: the left loop's legs go on through that fade.
    void tick(Gait next, float dt, float leave = kLoopFade, bool moving = true) {
        start = phase(1);
        elapsed += tickSec;
        tickSec = dt;
        oldPhase += oldStep;
        oldStep = 0;
        const bool left = gait.a.name.empty() && !old.a.name.empty() && elapsed < fade;
        const Gait& like = left ? old : gait;
        if (next.a.same(like.b) && next.b.same(like.a) && !next.a.same(next.b)) {
            std::swap(next.a, next.b);
            next.weight = 1 - next.weight;
        }
        // Back into the loop (or out of it again) before its fade is over: the fade runs back from the share it had.
        if (left && !next.a.name.empty()) {
            if (next.same(old) && underShare <= 0 && underSolved <= 0) {
                elapsed = (1 - elapsed / fade) * kLoopFade;
                fade = kLoopFade;
                start = oldPhase;
                step = next.hz * dt;
                lastWeight = old.weight;
                gait = next;
                old = {};
                return;
            }
            next = {};   // another loop waits for the end of the fade
        }
        const float back = !gait.a.name.empty() && old.a.name.empty() && elapsed < fade ? 1 - elapsed / fade : 0;
        // A clip change waits for the fade that is running: a second change would drop its half-blended pose.
        if (!next.same(gait) && !next.a.name.empty() && !gait.a.name.empty() &&
            !old.a.name.empty() && elapsed < .15f)
            next = gait;
        lastWeight = gait.weight;
        if (!next.same(gait)) {
            // What is on screen now, from the share the running fade has reached: the new outgoing pose keeps all of it.
            const bool blendIn = !gait.a.name.empty() && !old.a.name.empty() && elapsed < .15f;
            const bool solvedIn = !gait.a.name.empty() && old.a.name.empty() && !next.a.name.empty() && elapsed < fade;
            const float share = blendIn ? elapsed / .15f : solvedIn ? elapsed / fade : 1.0f;
            const Gait wasOld = old;
            const float wasPhase = oldPhase, wasTop = 1 - underShare - underSolved, wasSolved = underSolved;
            under = {};
            underShare = underSolved = 0;
            if (blendIn) {
                under = wasOld; underPhase = wasPhase;
                underShare = wasTop * (1 - share);
                underSolved = wasSolved * (1 - share);
            } else if (solvedIn) underSolved = 1 - share;
            old = gait;
            oldPhase = start;
            elapsed = 0;
            lastWeight = next.weight;
            fade = next.a.name.empty() ? std::max(leave, 1e-3f) : kLoopFade;
            if (next.a.name.empty()) elapsed = back * fade;
        }
        if (next.a.name.empty() && moving) oldStep = old.hz * dt;
        step = next.hz * dt;
        gait = next;
    }
};

} // namespace mc2clip

#endif // MECH_CLIP_STATE_H
