// Rules of the allied assault lance: what counts as spotted, whom it shoots when surprised, the counts the pay reads, how often it speaks.
// Pure rules, standard library only; nothing in the layer calls them yet.
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace mc2::techbrain {

// One row per enemy, flags merged by the caller. byPlayer: a unit under the player's commander holds the enemy in sight or on its
// own sensor now (a contact that only the shared team list carries does not count). Enemies seen by neither side are left out;
// a row with neither flag is ignored here as well.
struct Seen {
	std::uint64_t enemy = 0;
	float distance = 0.0f;
	bool byPlayer = false;
	bool byAlly = false;
};

inline int spottedCount(std::span<const Seen> rows) {
	int n = 0;
	for (const Seen& s : rows)
		if (s.byPlayer) ++n;
	return n;
}

struct AlliedPick {
	std::uint64_t target = 0;
	bool joinFire = false;
};

// A spotted enemy is shot together with the player; with none spotted the nearest enemy the allies hold is answered alone (surprised).
inline AlliedPick alliedTarget(std::span<const Seen> rows) {
	const Seen* player = nullptr;
	const Seen* ally = nullptr;
	for (const Seen& s : rows) {
		if (s.byPlayer && (!player || s.distance < player->distance)) player = &s;
		if (s.byAlly && (!ally || s.distance < ally->distance)) ally = &s;
	}
	if (player) return {player->enemy, true};
	if (ally) return {ally->enemy, false};
	return {};
}

struct AlliedCounts {
	std::int32_t spottedFirst = 0;
	std::int32_t alliesAlive = 0;
	float blindSeconds = 0.0f;
};

// An enemy counts once, in the step it first appears, and only when the player holds it in that step; player and ally together count for the player.
inline void noteSeen(AlliedCounts& c, std::span<const Seen> now, std::vector<std::uint64_t>& known) {
	for (const Seen& s : now) {
		if (!s.byPlayer && !s.byAlly) continue;
		if (std::find(known.begin(), known.end(), s.enemy) != known.end()) continue;
		const bool player = std::any_of(now.begin(), now.end(), [&](const Seen& o) { return o.enemy == s.enemy && o.byPlayer; });
		if (player) ++c.spottedFirst;
		known.push_back(s.enemy);
	}
}

inline void noteFight(AlliedCounts& c, bool alliesFiring, int spotted, float dt) {
	if (alliesFiring && spotted == 0) c.blindSeconds += dt;
}

template <class Archive> void serialize(Archive& a, AlliedCounts& c) { a(c.spottedFirst, c.alliesAlive, c.blindSeconds); }

enum class AlliedLine : std::uint8_t { Holding, Moving, Blind, FallingBack };

inline bool alliedMaySay(float& lastSaid, float now) {
	if (lastSaid >= 0.0f && now - lastSaid < 20.0f) return false;
	lastSaid = now;
	return true;
}

} // namespace mc2::techbrain
