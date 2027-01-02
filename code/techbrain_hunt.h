#pragma once
// Hunter lance rules as pure decisions; standard library only so the unit tests include it.
#include <cstdint>
#include <span>

namespace mc2::techbrain {

struct Prey {
	std::uint64_t wid;
	float value;   // battle value, given by the caller
	bool marked;   // the career names this unit
	bool gone;     // destroyed or withdrawn
};

// A marked unit that is still there wins; else the highest value, the lower wid on a tie; 0 when nothing is left.
inline std::uint64_t huntGoal(std::span<const Prey> p) {
	const Prey* best = nullptr;
	for (const Prey& c : p) {
		if (c.gone) continue;
		if (c.marked) return c.wid;
		if (!best || c.value > best->value || (c.value == best->value && c.wid < best->wid)) best = &c;
	}
	return best ? best->wid : 0;
}

inline constexpr float kHuntNearbyRange = 150.0f;
inline constexpr float kHuntRecentHit = 5.0f;
inline constexpr float kHuntLeaveStrengthLost = 0.5f;
inline constexpr float kHuntCoverRange = 300.0f;

inline bool huntMayShoot(std::uint64_t target, std::uint64_t goal, float distance, float sinceItHitAHunter) {
	return target == goal || distance <= kHuntNearbyRange || sinceItHitAHunter <= kHuntRecentHit;
}

inline bool huntLeaves(bool commanderDestroyed, float strengthLost) {
	return commanderDestroyed || strengthLost >= kHuntLeaveStrengthLost;
}

struct Friend {
	std::uint64_t wid;
	float distance;
	bool retreating;
	std::uint64_t lastAttacker;
};

// Only a steady unit covers; the nearest retreating friend in range that has an attacker decides.
inline std::uint64_t coverTarget(bool steady, std::span<const Friend> f) {
	if (!steady) return 0;
	const Friend* best = nullptr;
	for (const Friend& c : f) {
		if (!c.retreating || c.lastAttacker == 0 || c.distance > kHuntCoverRange) continue;
		if (!best || c.distance < best->distance) best = &c;
	}
	return best ? best->lastAttacker : 0;
}

} // namespace mc2::techbrain
