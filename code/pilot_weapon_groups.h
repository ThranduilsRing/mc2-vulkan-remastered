// Pilot weapon groups: which of the possessed mech's weapons fire on which of four group buttons, plus chain fire and the list highlight.
// WHAT: pure state + edit ops + fire selection, no engine types, so the grouping rules are unit-tested offline.
// WHY: MW-style piloting needs weapons assignable to groups; the sim fire path (range, recycle, heat, ammo) is untouched, this only
// decides WHICH weapon indices the pilot code offers to it each tick. Deterministic: edits arrive as journaled bit ops, no clocks.
#pragma once

#include <algorithm>
#include <span>

#include <cstdint>

namespace mc2::pilot {

inline constexpr int kMaxWeapons = 16;      // weapons tracked per mech; extras beyond this cannot fire from the pilot groups
inline constexpr int kNumGroups = 4;
inline constexpr int kChainDelayTicks = 6;  // held chain fire releases one weapon per 0.2 s (30 Hz sim)

// Weapon kinds, matching MasterComponent form: energy / ballistic / missile.
enum WeaponKind : std::uint8_t { kEnergy = 0, kBallistic = 1, kMissile = 2 };

// Edit ops, OR-ed into one word per sim tick (the journal stores it).
inline constexpr std::uint32_t kOpHighlightPrev = 1u << 0;
inline constexpr std::uint32_t kOpHighlightNext = 1u << 1;
inline constexpr std::uint32_t opToggleMember(int group) { return 1u << (2 + group); }    // group 0..3: highlighted weapon joins/leaves
inline constexpr std::uint32_t opToggleChain(int group) { return 1u << (6 + group); }     // group 0..3: chain fire on/off
inline constexpr std::uint32_t kOpResetDefaults = 1u << 10;

struct GroupSet {
	int n = 0;                              // weapon count (<= kMaxWeapons)
	std::uint8_t kind[kMaxWeapons] = {};
	std::uint8_t mask[kMaxWeapons] = {};    // bit g: the weapon is in group g+1
	std::uint8_t chain = 0;                 // bit g: group g+1 fires one weapon per press, cycling
	int lastW[kNumGroups] = {-1, -1, -1, -1};
	long lastChainTick[kNumGroups] = {-1000, -1000, -1000, -1000};
	int highlight = 0;
};

// Stock grouping: energy on 1, ballistic on 2, missiles on 3, group 4 empty.
inline void resetDefaults(GroupSet& s) {
	for (int i = 0; i < s.n; ++i) s.mask[i] = static_cast<std::uint8_t>(1u << (s.kind[i] > kMissile ? 0 : s.kind[i]));
	s.chain = 0;
	for (int g = 0; g < kNumGroups; ++g) { s.lastW[g] = -1; s.lastChainTick[g] = -1000; }
	s.highlight = 0;
}

inline GroupSet makeGroupSet(std::span<const std::uint8_t> kinds) {
	GroupSet s;
	s.n = static_cast<int>(std::min(kinds.size(), static_cast<std::size_t>(kMaxWeapons)));
	for (int i = 0; i < s.n; ++i) s.kind[i] = kinds[i];
	resetDefaults(s);
	return s;
}

// A saved set is only reused for the loadout it was built for.
inline bool sameLoadout(const GroupSet& s, std::span<const std::uint8_t> kinds) {
	const int c = static_cast<int>(std::min(kinds.size(), static_cast<std::size_t>(kMaxWeapons)));
	if (s.n != c) return false;
	for (int i = 0; i < c; ++i) if (s.kind[i] != kinds[i]) return false;
	return true;
}

inline void applyOps(GroupSet& s, std::uint32_t ops) {
	if (!ops || s.n == 0) return;
	if (ops & kOpResetDefaults) resetDefaults(s);
	if (ops & kOpHighlightPrev) s.highlight = (s.highlight + s.n - 1) % s.n;
	if (ops & kOpHighlightNext) s.highlight = (s.highlight + 1) % s.n;
	for (int g = 0; g < kNumGroups; ++g) {
		if (ops & opToggleMember(g)) s.mask[s.highlight] ^= static_cast<std::uint8_t>(1u << g);
		if (ops & opToggleChain(g)) s.chain ^= static_cast<std::uint8_t>(1u << g);
	}
}

// Weapons offered to the sim this tick by group fire (not chain): alpha = every weapon, else the members of the held non-chain groups.
// Returns the count written to out (ascending weapon index, no duplicates).
inline int groupFireList(const GroupSet& s, std::uint8_t heldGroups, bool alpha, int* out) {
	const std::uint8_t plain = static_cast<std::uint8_t>(heldGroups & ~s.chain);
	int k = 0;
	for (int w = 0; w < s.n; ++w)
		if (alpha || (s.mask[w] & plain)) out[k++] = w;
	return k;
}

// Chain fire for one group: the members in firing order, starting AFTER the weapon fired last (cycling); the caller tries them in order and
// stops at the first the sim accepts. Returns the count written to out.
inline int chainCandidates(const GroupSet& s, int group, int* out) {
	int k = 0;
	const int start = s.lastW[group] + 1;
	for (int i = 0; i < s.n; ++i) {
		const int w = (start + i) % s.n;
		if (s.mask[w] & (1u << group)) out[k++] = w;
	}
	return k;
}

inline void chainFired(GroupSet& s, int group, int w, long tick) { s.lastW[group] = w; s.lastChainTick[group] = tick; }

// A held chain group releases its next weapon when the delay has passed; a fresh press always does.
inline bool chainDue(const GroupSet& s, int group, long tick, bool freshPress) { return freshPress || tick - s.lastChainTick[group] >= kChainDelayTicks; }

}  // namespace mc2::pilot
