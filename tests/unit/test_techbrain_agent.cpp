// Trigger: code/techbrain_agent.h (Percept, Decision and the think step of the TechBrain layer).
#include "doctest.h"

#include "techbrain_agent.h"

using namespace mc2::techbrain;

namespace {

// An engaged unit on the authored pursuit order with `count` contacts 400, 450, ... away.
Percept seen(int count, int level = 0) {
	Percept p;
	p.self = 1;
	p.now = 100.0f;
	p.level = level;
	p.authoredPursuit = true;
	p.n = count;
	for (int i = 0; i < count; ++i) {
		p.cands[i] = {static_cast<std::uint64_t>(10 + i), 400.0f + 50.0f * static_cast<float>(i), 1.0f, 0, 1.0f};
		p.candPos[i] = {400.0f + 50.0f * static_cast<float>(i), 0.0f};
	}
	return p;
}

UnitState reacted() { UnitState st; st.seenAt = 0.0f; return st; }

}  // namespace

TEST_CASE("unit agent: a unit that is not engaged resets and does nothing") {
	Percept p = seen(1);
	p.authoredPursuit = false;
	UnitState st = reacted();
	FocusBoard board;
	const Decision d = think(p, st, board);
	CHECK(d.act == Act::None);
	CHECK(d.why == Why::NotEngaged);
	CHECK(st.seenAt == -1.0f);
	CHECK(st.target == 0);
	CHECK(st.nextThink == p.now);
}

TEST_CASE("unit agent: a subordinate follows its leader, else a mate") {
	FocusBoard board;
	Percept p = seen(2, 1);
	p.leader = 2;
	p.leaderDistance = 100.0f;
	board.note(2, p.cands[1].wid, p.now);
	UnitState st = reacted();
	Decision d = think(p, st, board);
	CHECK(d.target == p.cands[1].wid);
	CHECK(d.why == Why::LeaderTarget);

	p = seen(2, 2);
	p.leader = 2;
	p.leaderDistance = params(2).commandRadius + 1.0f;
	p.allyCount = 1;
	p.allyWid[0] = 3;
	p.allyDistance[0] = 500.0f;
	FocusBoard mates;
	mates.note(3, p.cands[1].wid, p.now);
	UnitState st2 = reacted();
	d = think(p, st2, mates);
	CHECK(d.target == p.cands[1].wid);
	CHECK(d.why == Why::MateTarget);
}

TEST_CASE("unit agent: own choice follows the level's mode and names a runner-up") {
	constexpr Why expected[kLevelCount] = {Why::OwnNearest, Why::OwnWeakest, Why::OwnFocus, Why::OwnThreat};
	for (int level = 0; level < kLevelCount; ++level) {
		Percept p = seen(3, level);
		p.cands[1].health = 0.2f;
		p.cands[1].attackers = 2;
		p.cands[1].threat = 9.0f;
		UnitState st = reacted();
		FocusBoard board;
		const Decision d = think(p, st, board);
		const int pick = pickTarget(std::span<const Candidate>(p.cands.data(), 3), params(level).target);
		CHECK(d.target == p.cands[pick].wid);
		CHECK(d.why == expected[level]);
		CHECK(d.runnerUp >= 0);
		CHECK(d.runnerUp != pick);
	}
}

TEST_CASE("unit agent: first sight waits for the reaction time") {
	Percept p = seen(1);
	UnitState st;
	FocusBoard board;
	Decision d = think(p, st, board);
	CHECK(d.act == Act::None);
	CHECK(d.why == Why::Reacting);
	CHECK(st.nextThink == doctest::Approx(p.now + 0.25f));
	p.now += params(0).reactionSec;
	d = think(p, st, board);
	CHECK(d.act == Act::Attack);
	CHECK(d.write);
}

TEST_CASE("unit agent: the order the unit already follows is not written again") {
	Percept p = seen(1);
	UnitState st = reacted();
	FocusBoard board;
	const Decision first = think(p, st, board);
	REQUIRE(first.write);
	p.now = st.nextThink;
	p.curIsAttack = true;
	p.curTarget = first.target;
	p.curTactic = first.tactic;
	const Decision d = think(p, st, board);
	CHECK_FALSE(d.write);
	CHECK(d.why == Why::SameOrder);
	CHECK(board.attackers(first.target, 0, p.now) == 1);
}

TEST_CASE("unit agent: a badly hurt unit outnumbered retreats to its post") {
	Percept p = seen(1);
	p.effectiveness = 0.35f;
	p.alliesAlive = 1;
	p.enemiesNear = 3;
	UnitState st = reacted();
	st.postSet = true;
	st.post[0] = -1000.0f;
	FocusBoard board;
	Decision hit;
	for (int step = 0; step < 6; ++step) {
		const Decision d = think(p, st, board);
		CHECK(d.moraleWhy != Why::LeaderLost);
		if (d.act == Act::Retreat && hit.act == Act::None) hit = d;
		p.now = st.nextThink;
	}
	REQUIRE(hit.act == Act::Retreat);
	CHECK(hit.write);
	CHECK(hit.to.x == doctest::Approx(-1000.0f));
	CHECK(hit.why == Why::OwnDamage);
}

TEST_CASE("unit agent: a shaken unit fights from the withdrawing posture whatever was drawn") {
	Percept p = seen(1);
	p.drawnTactic = 4;
	UnitState st = reacted();
	st.morale = {0.6f, MoraleState::Shaken};
	FocusBoard board;
	const Decision d = think(p, st, board);
	REQUIRE(d.act == Act::Attack);
	CHECK(d.tactic == kTacticFightingWithdraw);
	CHECK(st.tactic == 4);
}

TEST_CASE("unit agent: infantry holds its ground, support only withdraws") {
	Percept p = seen(1);
	p.kind = UnitKind::Infantry;
	UnitState st = reacted();
	st.morale = {0.1f, MoraleState::Shaken};
	FocusBoard board;
	Decision d = think(p, st, board);
	CHECK(d.act == Act::Attack);
	CHECK(st.morale.state == MoraleState::Shaken);

	Percept s = seen(1);
	s.kind = UnitKind::Support;
	s.cands[0].distance = 800.0f;
	UnitState sst = reacted();
	d = think(s, sst, board);
	CHECK(d.act == Act::Retreat);
	CHECK(d.why == Why::SupportAlarm);
}
