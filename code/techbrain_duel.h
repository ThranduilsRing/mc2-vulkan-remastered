#pragma once
// TechBrain duel rules: who fights whom when a unit keeps to a one-on-one, when a breach is only a warning and when it is a broken word.
// Pure and engine free. Pairs are not stored here: the caller keeps them in the engine's challenger field and passes them in as claims.
// Credit: UseZellbrigen, BreakIfCheated, the escalation and the leash of 600 are Methuselas's design.
#include "techbrain_layer.h"

#include <cstdint>
#include <span>

namespace mc2::techbrain {

inline constexpr float kDuelLeash = 600.0f;     // an opponent farther than this is let go
inline constexpr float kDuelHitWindow = 5.0f;   // hits by one offender closer than this to the last counted one are the same offence
inline constexpr int kDuelTeams = 8;
inline constexpr float kDuelBeatenEffectiveness = 0.15f;

enum class DuelVerdict : std::uint8_t { Honoured, Warned, Broken };

// opponent: the unit this claim's owner fights; challenger: the unit that fights it back.
struct Claim { std::uint64_t opponent, challenger; };

// Index into c (ascending distance) of the unit's target: its own opponent while it is listed and within the leash, else the nearest
// candidate nobody has claimed, else kNoTarget (it waits). Writes nothing.
inline int duelChoose(std::uint64_t unit, std::span<const Candidate> c, std::span<const Claim> claims) {
	const int n = static_cast<int>(c.size());
	for (const Claim& k : claims) {
		if (k.challenger != unit) continue;
		for (int i = 0; i < n; ++i)
			if (c[i].wid == k.opponent) {
				if (c[i].distance <= kDuelLeash) return i;
				break;
			}
	}
	for (int i = 0; i < n; ++i) {
		bool named = false;
		for (const Claim& k : claims)
			if (k.opponent == c[i].wid) { named = true; break; }
		if (!named) return i;
	}
	return kNoTarget;
}

struct DuelSide {
	std::uint64_t offender = 0;
	float at = -1.0e9f;   // time of the last counted offence
	std::int32_t offences = 0;
	DuelVerdict verdict = DuelVerdict::Honoured;
};

// A hit on a member of this side. The caller filters hits from a third side and exempt splash first.
// canAcceptChallenge: attacker and victim are both unpaired, so they become a pair (the caller does it).
inline DuelVerdict duelHit(DuelSide& side, std::uint64_t attacker, bool attackerIsVictimsOpponent, bool canAcceptChallenge, float now,
                           int warnings) {
	if (side.verdict == DuelVerdict::Broken) return side.verdict;
	if (attacker == 0) return side.verdict = DuelVerdict::Broken;
	if (attackerIsVictimsOpponent || canAcceptChallenge) return side.verdict;
	if (attacker == side.offender && now - side.at < kDuelHitWindow) return side.verdict;
	side.offender = attacker;
	side.at = now;
	++side.offences;
	return side.verdict = side.offences > warnings ? DuelVerdict::Broken : DuelVerdict::Warned;
}

// One field list for both directions; a verdict byte above Broken reads as Broken.
template <class Archive> void serialize(Archive& a, DuelSide& s) {
	auto verdict = static_cast<std::uint8_t>(s.verdict);
	a(s.offender, s.at, s.offences, verdict);
	if (!a.reading() || !a.good()) return;
	s.verdict = verdict > static_cast<std::uint8_t>(DuelVerdict::Broken) ? DuelVerdict::Broken : static_cast<DuelVerdict>(verdict);
}

// No order against a disabled or nearly dead target while the word is honoured.
constexpr bool duelBeaten(bool disabled, float effectiveness) { return disabled || effectiveness < kDuelBeatenEffectiveness; }

}  // namespace mc2::techbrain
