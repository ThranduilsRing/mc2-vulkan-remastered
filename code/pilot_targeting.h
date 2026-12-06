// Pilot target lock selection and damage-doll classification (pure, no engine types, unit-tested offline).
// WHAT: which enemy the possessed mech has locked after a target key (nearest, next, previous, under the reticle, clear), and how a body
// location's armour and structure read as one damage level for the paper doll.
// WHY: the lock must be a deterministic function of the sim state and the journaled key ops so replays reproduce it; the doll colours
// come from the same per-location armour/structure the tactical UI sums, never a separate damage model.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mc2::pilot {

inline constexpr std::uint32_t kOpTargetNearest = 1u << 16;
inline constexpr std::uint32_t kOpTargetNext = 1u << 17;
inline constexpr std::uint32_t kOpTargetPrev = 1u << 18;
inline constexpr std::uint32_t kOpTargetReticle = 1u << 19;
inline constexpr std::uint32_t kOpTargetClear = 1u << 20;
inline constexpr std::uint32_t kTargetOpsMask = 0x1Fu << 16;

struct TargetCand { int id = 0; float distM = 0.0f; };

inline bool candBefore(const TargetCand& a, const TargetCand& b) { return a.distM != b.distM ? a.distM < b.distM : a.id < b.id; }

// The new lock (0 = none) after this tick's ops. Candidates are the live enemies; they are ordered by range, then id, so the cycle
// order is stable. A lock whose mech is no longer a candidate (dead, gone) drops first. Ops apply in the order clear, nearest, next,
// previous, reticle.
inline int pickTarget(std::uint32_t ops, TargetCand* c, int n, int lockedId, int reticleId) {
	std::sort(c, c + n, candBefore);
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

}  // namespace mc2::pilot
