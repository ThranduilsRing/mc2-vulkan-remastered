#pragma once
// A group's five states as one pure table: the caller fills the facts and the rule, this writes no order and reads no game state.
#include <cstdint>

namespace mc2::techbrain {

enum class GroupState : std::uint8_t { FollowPlan, Hold, Advance, BlindAdvance, FallBack };
inline constexpr std::uint8_t kGroupStateLast = static_cast<std::uint8_t>(GroupState::FallBack);

struct GroupFacts {
	bool atLine = false;
	int spotted = 0;             // targets known now
	float sinceSpotted = 1.0e9f; // seconds since the last one; large when never
	float lost = 0.0f;           // share of starting strength lost, 0..1
	float odds = 0.0f;           // known enemy battle value near the target over own
};

struct GroupRule {
	float waitSeconds = 240.0f;
	float fallBackAt = 0.5f;
	float maxOdds = 3.0f;
	float forget = 20.0f;
};

struct GroupMind {
	GroupState state = GroupState::FollowPlan;
	float holdSince = -1.0f;
	bool clockEnded = false;
};

// First match wins. Entering Hold always returns Hold on that call, even after the wait clock has ended: the group leaves it for
// BlindAdvance on the next step that sees nothing and has no reason to fall back.
inline GroupState groupStep(GroupMind& m, const GroupFacts& f, const GroupRule& r, float now) {
	auto enterHold = [&]() { m.state = GroupState::Hold; m.holdSince = now; return m.state; };
	if (f.lost >= r.fallBackAt || f.odds > r.maxOdds) return m.state = GroupState::FallBack;
	if (m.state == GroupState::FallBack) return enterHold();
	if (f.spotted > 0) return m.state = GroupState::Advance;
	if (m.state == GroupState::Advance && f.sinceSpotted >= r.forget) return enterHold();
	if (m.state == GroupState::FollowPlan && f.atLine) return enterHold();
	if (m.state == GroupState::Hold && (m.clockEnded || now - m.holdSince >= r.waitSeconds)) {
		m.clockEnded = true;
		return m.state = GroupState::BlindAdvance;
	}
	return m.state;
}

// One field list for both directions (save_archive.h Archive); a state byte outside the enum rejects the record.
template <class Archive> void serialize(Archive& a, GroupMind& m) {
	auto state = static_cast<std::uint8_t>(m.state);
	a(state, m.holdSince, m.clockEnded);
	if (!a.reading() || !a.good()) return;
	if (state > kGroupStateLast) { a.reject("techbrain_group"); return; }
	m.state = static_cast<GroupState>(state);
}

}  // namespace mc2::techbrain
