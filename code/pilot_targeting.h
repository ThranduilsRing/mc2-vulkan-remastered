// Pilot target lock selection and damage-doll classification (pure, no engine types, unit-tested offline).
// WHAT: which enemy the possessed mech has locked after a target key (nearest, next, previous, under the reticle, clear), and how a body
// location's armour and structure read as one damage level for the paper doll.
// WHY: the lock must be a deterministic function of the sim state and the journaled key ops so replays reproduce it; the doll colours
// come from the same per-location armour/structure the tactical UI sums, never a separate damage model.
#pragma once

#include <optional>
#include <span>

#include <algorithm>
#include <cmath>

#include "math/sim_math.h"
#include <cstdint>

namespace mc2::pilot {

inline constexpr std::uint32_t kOpTargetNearest = 1u << 16;
inline constexpr std::uint32_t kOpTargetNext = 1u << 17;
inline constexpr std::uint32_t kOpTargetPrev = 1u << 18;
inline constexpr std::uint32_t kOpTargetReticle = 1u << 19;
inline constexpr std::uint32_t kOpTargetClear = 1u << 20;
inline constexpr std::uint32_t kOpShoulderSwap = 1u << 21;   // swap the over-the-shoulder side (journaled: the side moves the aim ray)
inline constexpr std::uint32_t kTargetOpsMask = 0x1Fu << 16;

// Lance orders from the cockpit (F1 follow me, F2 move to the reticle point, F3 attack the lock, F4 hold). Journaled with the weapon ops so a replay
// reissues them on the same tick.
inline constexpr std::uint32_t kOpLanceFollow = 1u << 22;
inline constexpr std::uint32_t kOpLanceMove = 1u << 23;
inline constexpr std::uint32_t kOpLanceAttack = 1u << 24;
inline constexpr std::uint32_t kOpLanceHold = 1u << 25;
inline constexpr std::uint32_t kOpLanceFree = 1u << 26;   // F5, pilot-only missions: every mate attacks the enemy nearest to it
inline constexpr std::uint32_t kLanceOpsMask = 0x1Fu << 22;
enum class LanceOrder : std::uint8_t { None, Follow, Move, Attack, Hold, Free };
// The order the tick's ops ask for; with two keys in one tick the later key (F4 over F1) wins.
inline LanceOrder lanceOrderOf(std::uint32_t ops) {
	if (ops & kOpLanceFree) return LanceOrder::Free;
	if (ops & kOpLanceHold) return LanceOrder::Hold;
	if (ops & kOpLanceAttack) return LanceOrder::Attack;
	if (ops & kOpLanceMove) return LanceOrder::Move;
	if (ops & kOpLanceFollow) return LanceOrder::Follow;
	return LanceOrder::None;
}
inline const char* lanceOrderTag(LanceOrder o) {
	switch (o) { case LanceOrder::Follow: return "FOLLOW"; case LanceOrder::Move: return "MOVING"; case LanceOrder::Attack: return "ATTACK"; case LanceOrder::Hold: return "HOLD"; case LanceOrder::Free: return "FREE"; default: return ""; }
}
// Follow: the lance is re-sent to the pilot's position when kFollowReissueTicks have passed since the last send and the pilot has moved kFollowReissueMeters.
inline constexpr int kFollowReissueTicks = 60;
inline constexpr float kFollowReissueMeters = 15.0f;
inline constexpr float kFreeRegroupMeters = 60.0f;   // free fire with no enemy in sight: a mate farther than this from the pilot comes back
inline bool followDue(long ticksSince, float movedMeters) { return ticksSince >= kFollowReissueTicks && movedMeters >= kFollowReissueMeters; }

// Piloted-fire aim assist (the "Pilot aim assist" option; the values are journaled as mode+1 in the tick row's flag bits 6-7, so a third
// value fits). 0 Off = pure manual aim: only a ray that strikes a unit connects. 1 Lock assist = a shot whose ray strikes nothing goes
// at the locked target with the stock to-hit roll. Values this build does not know act as Off.
inline constexpr int kAimAssistOff = 0, kAimAssistLock = 1, kAimAssistModes = 2;
inline int clampAimAssist(int m) { return (m >= 0 && m < kAimAssistModes) ? m : kAimAssistOff; }
inline bool aimFallsBackToLock(int mode, bool rayStruckUnit, bool haveLock, bool blocked = false) {
	return clampAimAssist(mode) == kAimAssistLock && !rayStruckUnit && haveLock && !blocked;
}
inline const char* aimAssistTag(int mode) { return clampAimAssist(mode) == kAimAssistLock ? "FIRE: LOCK ASSIST" : "FIRE: MANUAL AIM"; }

// Report the destination actually tested. A short-range secondary must
// never mark a volley that can reach as impossible, even during recycle.
struct Volley {
	bool reachable = false, sightRange = false, lockRange = false, masked = false;
	void check(bool inRange, bool usesLock) {
		if (inRange) reachable = true;
		else (usesLock ? lockRange : sightRange) = true;
	}
	const char* warning(bool offSight) const {
		if (reachable) return nullptr;
		if (masked) return "MUZZLE BLOCKED";
		if (!sightRange && !lockRange) return nullptr;
		if (sightRange && lockRange) return "OUT OF RANGE";
		if (lockRange) return "LOCK OUT OF RANGE";
		return offSight ? "LOCK OFF SIGHT" : "SIGHT OUT OF RANGE";
	}
};

// A unit that still counts as a target or a map contact: a destroyed or disabled wreck is neither (stock tactical map rule, gametacmap.cpp extractBlips).
// A mover freed by objectRemove (getExists() false) has no pilot and stale flags: it is no contact either.
inline bool liveContact(bool destroyed, bool disabled, bool exists = true) { return exists && !destroyed && !disabled; }

// Runs `f` on a target's pilot when it has one. A mover removed from the mission (freeMover -> release()) has a null pilot while its
// handle can still be fired at; every pilot call on a fired-at target goes through here.
template <class Pilot, class F>
inline bool withTargetPilot(Pilot* pilot, F&& f) { if (!pilot) return false; f(*pilot); return true; }

// Where a lock-required missile (LRM family, Streak) goes. The pilot's own target lock (what the HUD shows as LOCK) wins: an indirect
// arcing weapon flies to it whatever the reticle ray hit on the way (rocks, props). Else the reticle-dwell lock; else no shot.
enum class MissileAim { None, TargetLock, ReticleLock };
inline MissileAim missileAimSource(bool haveTargetLock, bool targetLockInReach, bool reticleLocked) {
	if (haveTargetLock && targetLockInReach) return MissileAim::TargetLock;
	return reticleLocked ? MissileAim::ReticleLock : MissileAim::None;
}

// The manual hit-section override (guaranteed hit) belongs to the reticle target only; a missile redirected to another target rolls normally.
inline bool missileSectionApplies(bool lockRequiredWeapon, bool missileTargetIsReticleTarget) { return !lockRequiredWeapon || missileTargetIsReticleTarget; }

struct TargetCand { int id = 0; float distM = 0.0f; };

inline bool candBefore(const TargetCand& a, const TargetCand& b) { return a.distM != b.distM ? a.distM < b.distM : a.id < b.id; }

// The new lock (0 = none) after this tick's ops. Candidates are the live enemies; they are ordered by range, then id, so the cycle
// order is stable. A lock whose mech is no longer a candidate (dead, gone) drops first. Ops apply in the order clear, nearest, next,
// previous, reticle.
inline int pickTarget(std::uint32_t ops, std::span<TargetCand> c, int lockedId, int reticleId) {
	std::sort(c.begin(), c.end(), candBefore);
	const int n = static_cast<int>(c.size());
	int at = -1;
	for (int i = 0; i < n; ++i) if (c[i].id == lockedId) { at = i; break; }
	if (at < 0) lockedId = 0;
	if (ops & kOpTargetClear) { lockedId = 0; at = -1; }
	if (n <= 0) return 0;
	if (ops & kOpTargetNearest) { lockedId = c[0].id; at = 0; }
	if (ops & kOpTargetNext) { at = at < 0 ? 0 : (at + 1) % n; lockedId = c[at].id; }
	if (ops & kOpTargetPrev) { at = at < 0 ? n - 1 : (at + n - 1) % n; lockedId = c[at].id; }
	if ((ops & kOpTargetReticle) && reticleId != 0)
		for (int i = 0; i < n; ++i) if (c[i].id == reticleId) { lockedId = reticleId; break; }
	return lockedId;
}

// One doll cell: the armour and the internal structure of a body location, as fractions 0..1 of their maximum.
enum class DollLevel : std::uint8_t { Full, Scratched, Damaged, Critical, Destroyed };

// Armour carries the level while any is left (>75 percent full, >40 scratched... below damaged); once it is gone the location reads
// critical, and with the structure gone as well it is destroyed. A location with no maximum armour (none fitted) reads by structure.
inline DollLevel dollLevel(float armorCur, float armorMax, float structCur, float structMax) {
	if (structMax > 0.0f && structCur <= 0.0f) return DollLevel::Destroyed;
	if (armorMax > 0.0f) {
		const float f = armorCur / armorMax;
		if (f > 0.75f) return DollLevel::Full;
		if (f > 0.40f) return DollLevel::Scratched;
		if (f > 0.0f) return DollLevel::Damaged;
		return DollLevel::Critical;
	}
	if (structMax > 0.0f) {
		const float f = structCur / structMax;
		return f > 0.75f ? DollLevel::Full : f > 0.4f ? DollLevel::Scratched : f > 0.0f ? DollLevel::Damaged : DollLevel::Destroyed;
	}
	return DollLevel::Full;
}

// Heading of a target relative to the possessed mech's torso (degrees, +right, -180..180), from world offsets and the torso unit heading.
inline float relBearingDeg(float dx, float dy, float hx, float hy) {
	const float cross = hx * dy - hy * dx, dot = hx * dx + hy * dy;
	// atan2 of (right component, forward component); world +y forward for h=(0,1) => right is +x, so right = -cross
	return -std::atan2(cross, dot) * 57.29577951308232f;
}

// Which mech F8 possesses and which Tab/Shift+Tab switches to. Only the player's own commandable mechs qualify: allied AI mechs share the
// home team but belong to another commander. The order is the object manager's, so the choice is deterministic.
struct MechCand { int id = 0; bool own = false; bool selected = false; bool alive = true; bool disabled = false; bool onGui = true; };
inline bool mechEligible(const MechCand& c) { return c.own && c.alive && !c.disabled; }
inline bool takesLanceOrder(const MechCand& c) { return mechEligible(c); }   // the filter of issueLanceOrder; the roster shows a tag only for these

// F8: the selected own mech, else the first eligible one, or no result ("No mech to pilot").
inline std::optional<int> pickInitialMech(std::span<const MechCand> c) {
	std::optional<int> first;
	for (const auto& candidate : c) {
		if (!mechEligible(candidate)) continue;
		if (candidate.selected) return candidate.id;
		if (!first) first = candidate.id;
	}
	return first;
}

// Pilot only: the seat is the mech kept from before (a save, or the one driven so far) when it is still an own mech, even when it is down; else the
// first own mech on the force bar, which is the dropped force: a mission part that starts destroyed (it links up later) is own but not on the force bar.
inline std::optional<int> pickOnlySeat(std::span<const MechCand> c, std::optional<int> kept) {
	if (kept) for (const auto& k : c) if (k.own && k.id == *kept) return k.id;
	for (const auto& k : c) if (k.own && k.onGui) return k.id;
	return std::nullopt;
}

// Tab (dir +1) / Shift+Tab (dir -1): the next eligible own mech after cur, wrapping, or no result if no other mech qualifies.
inline std::optional<int> pickSwitchMech(std::span<const MechCand> c, int cur, int dir) {
	const int n = static_cast<int>(c.size());
	int at = -1, count = 0;
	for (int i = 0; i < n; ++i) { if (!mechEligible(c[i]) && c[i].id != cur) continue; if (c[i].id == cur) at = count; ++count; }
	if (count == 0) return std::nullopt;
	int want = (at < 0) ? (dir > 0 ? 0 : count - 1) : ((at + (dir > 0 ? 1 : count - 1)) % count);
	for (int i = 0, k = 0; i < n; ++i) {
		if (!mechEligible(c[i]) && c[i].id != cur) continue;
		if (k++ != want) continue;
		if (c[i].id != cur) return c[i].id;
		break;
	}
	return std::nullopt;
}



// Distance along a unit-direction ray at which it first enters a sphere, or -1 for a miss or a sphere behind the eye. The reticle ray uses it
// for every mech, building and turret, then keeps the nearest hit (terrain included), so a hangar in front of an enemy blocks the aim.
inline float raySphereHit(const float eye[3], const float dir[3], const float c[3], float r) {
	const float ox = c[0] - eye[0], oy = c[1] - eye[1], oz = c[2] - eye[2];
	const float tc = ox * dir[0] + oy * dir[1] + oz * dir[2];
	if (tc <= 0.0f) return -1.0f;
	const float d2 = ox * ox + oy * oy + oz * oz - tc * tc;
	if (d2 > r * r) return -1.0f;
	const float th = tc - std::sqrt(r * r - d2);
	return th > 0.0f ? th : -1.0f;
}

// Upright cylinder pick volume (a building's footprint radius r up to height h above `base`): the distance along the ray to its first
// surface (side or top cap), or -1 for a miss, from inside, or behind the eye. z is the up axis.
// WHAT: the structure pick volume. WHY: the extent sphere (7 m for the mc2_01 hangar) is far narrower than the visible hull, so a reticle on the hull edge struck nothing and never locked.
inline float rayCylinderHit(const float eye[3], const float dir[3], const float base[3], float r, float h) {
	float tEnter = 0.0f, tExit = 1.0e30f;
	const float ox = eye[0] - base[0], oy = eye[1] - base[1];
	const float a = dir[0] * dir[0] + dir[1] * dir[1];
	if (a > 1.0e-12f) {
		const float b = ox * dir[0] + oy * dir[1], c = ox * ox + oy * oy - r * r;
		const float disc = b * b - a * c;
		if (disc < 0.0f) return -1.0f;
		const float sq = std::sqrt(disc);
		tEnter = (-b - sq) / a; tExit = (-b + sq) / a;
	} else if (ox * ox + oy * oy > r * r) return -1.0f;
	if (std::fabs(dir[2]) > 1.0e-9f) {
		float t0 = (base[2] - eye[2]) / dir[2], t1 = (base[2] + h - eye[2]) / dir[2];
		if (t0 > t1) std::swap(t0, t1);
		tEnter = std::max(tEnter, t0); tExit = std::min(tExit, t1);
	} else if (eye[2] < base[2] || eye[2] > base[2] + h) return -1.0f;
	if (tEnter > tExit || tEnter <= 0.0f) return -1.0f;
	return tEnter;
}

// Angle (degrees) between the ray and the nearest edge of a sphere of radius r around `centre`: 0 when the ray passes through it.
// WHAT: how far a structure's volume is from the reticle. WHY: the acquire and hold cones measure to the volume, not to its centre point.
inline float angleToVolumeDeg(const float eye[3], const float dir[3], const float centre[3], float r) {
	const float ox = centre[0] - eye[0], oy = centre[1] - eye[1], oz = centre[2] - eye[2];
	const float len = std::sqrt(ox * ox + oy * oy + oz * oz);
	if (len < 1.0e-3f || len <= r) return 0.0f;   // the eye is inside the volume: every ray starts in it
	const float cs = std::clamp((ox * dir[0] + oy * dir[1] + oz * dir[2]) / len, -1.0f, 1.0f);
	const float ang = mc2::sim::math::acos(cs) * (180.0f / 3.14159265358979f);
	const float half = mc2::sim::math::asin(std::clamp(r / len, 0.0f, 1.0f)) * (180.0f / 3.14159265358979f);
	return std::max(0.0f, ang - half);
}

// Distance from a point to the nearest surface of a structure's volume: a vertical cylinder (base centre, radius r, height h) when
// cylinder, else a sphere of radius r around `centre`. 0 inside. WHY: reach is measured to the near surface, not to the base point.
inline float distToVolume(const float p[3], bool cylinder, const float base[3], const float centre[3], float r, float h) {
	if (!cylinder) {
		const float ox = centre[0] - p[0], oy = centre[1] - p[1], oz = centre[2] - p[2];
		return std::max(0.0f, std::sqrt(ox * ox + oy * oy + oz * oz) - r);
	}
	const float dxy = std::max(0.0f, std::sqrt((base[0] - p[0]) * (base[0] - p[0]) + (base[1] - p[1]) * (base[1] - p[1])) - r);
	const float dz = std::max({0.0f, base[2] - p[2], p[2] - (base[2] + h)});
	return std::sqrt(dxy * dxy + dz * dz);
}

// What a building/turret sphere hit at distance th does to the aim, given the nearest hit so far (terrain or mover) tBest:
// None = missed or farther than tBest; Target = a non-friendly structure becomes the shot's target; Block = a friendly one only stops the ray.
enum class StructureStrike { None, Target, Block };
inline StructureStrike structureStrike(float th, float tBest, bool ours) {
	if (th <= 0.0f || th >= tBest) return StructureStrike::None;
	return ours ? StructureStrike::Block : StructureStrike::Target;
}

// Missile lock (LRM family, Streak SRM): a detected, in-range target inside kLockAcquireDeg of the reticle ray (or struck by
// it) held for kLockDwellTicks acquires; off the target the dwell fades instead of resetting. A lock holds while its target stays
// within kLockHoldDeg of the ray, wider than the acquire cone, and survives kLockGraceTicks off target (reticle pushed off, a
// moment undetected, briefly out of range) before it drops; a destroyed target drops it at once.
// WHAT: a pure per-sim-tick state machine. WHY: replays must reproduce the lock from sim state alone (it is not journaled), and the rule is tunable in one place.
constexpr int kLockDwellTicks = 15;       // 0.5 s at the 30 Hz sim (the owner's number)
constexpr int kLockDwellDecay = 1;        // ticks of dwell progress lost per tick without a target
constexpr float kLockAcquireDeg = 6.0f;   // a detected, in-range target this close to the reticle ray starts the dwell (owner 12-07: LRMs took too much effort; was 3)
constexpr float kLockHoldDeg = 16.0f;     // the lock is kept while the target stays this close to the ray (was 10)
constexpr int kLockGraceTicks = 38;       // 1.25 s outside the hold cone before a lock drops (was 0.75 s)
struct MissileLock { std::uint32_t id = 0; int dwell = 0; bool locked = false; int grace = 0; };
struct LockSample {
	std::uint32_t reticleId = 0;       // detected, in-range target the reticle ray strikes or that sits inside the acquire cone (0 = none)
	bool targetExists = false;         // the lock's target still exists and is not destroyed
	bool heldValid = false;            // the locked target is detected and in range
	float heldAngleDeg = 0.0f;         // angle between the reticle ray and the direction to the locked target
};
inline MissileLock lockStep(MissileLock s, const LockSample& in) {
	if (s.locked) {
		if (!in.targetExists) return MissileLock{};
		if (in.heldValid && in.heldAngleDeg <= kLockHoldDeg) { s.grace = 0; return s; }
		if (++s.grace > kLockGraceTicks) return MissileLock{};   // dropped: acquisition restarts from the next tick
		return s;
	}
	if (in.reticleId == 0) { s.dwell = std::max(0, s.dwell - kLockDwellDecay); return s; }
	if (s.id != in.reticleId) { s.id = in.reticleId; s.dwell = 0; }
	s.dwell = std::min(s.dwell + 1, kLockDwellTicks);
	if (s.dwell >= kLockDwellTicks) { s.locked = true; s.grace = 0; }
	return s;
}

}  // namespace mc2::pilot
