#include "doctest.h"
#include "techbrain_group.h"
#include "save_archive.h"

using namespace mc2::techbrain;

namespace {
const GroupState kAll[] = {GroupState::FollowPlan, GroupState::Hold, GroupState::Advance, GroupState::BlindAdvance, GroupState::FallBack};
GroupMind from(GroupState s) { GroupMind m; m.state = s; m.holdSince = 0.0f; return m; }
}

TEST_CASE("unit group: follows the plan until the line, then holds, then advances blind") {
	GroupRule r; GroupFacts f; GroupMind m;
	CHECK(groupStep(m, f, r, 0.0f) == GroupState::FollowPlan);
	f.atLine = true;
	CHECK(groupStep(m, f, r, 10.0f) == GroupState::Hold);
	CHECK(groupStep(m, f, r, 10.0f + r.waitSeconds - 1.0f) == GroupState::Hold);
	CHECK(groupStep(m, f, r, 10.0f + r.waitSeconds) == GroupState::BlindAdvance);
	CHECK(m.clockEnded);
}

TEST_CASE("unit group: a spotted target advances and the group forgets it") {
	GroupRule r; GroupFacts f; GroupMind m = from(GroupState::Hold);
	f.spotted = 1; f.sinceSpotted = 0.0f;
	CHECK(groupStep(m, f, r, 1.0f) == GroupState::Advance);
	f.spotted = 0; f.sinceSpotted = r.forget - 1.0f;
	CHECK(groupStep(m, f, r, 2.0f) == GroupState::Advance);
	f.sinceSpotted = r.forget;
	CHECK(groupStep(m, f, r, 3.0f) == GroupState::Hold);
}

TEST_CASE("unit group: never advances above the odds limit, a beaten group stays back") {
	GroupRule r;
	for (GroupState s : kAll) {
		GroupFacts f; f.spotted = 1; f.odds = r.maxOdds;
		GroupMind m = from(s);
		if (s != GroupState::FallBack) CHECK(groupStep(m, f, r, 1.0f) == GroupState::Advance);
		f.odds = r.maxOdds + 0.1f;
		m = from(s);
		CHECK(groupStep(m, f, r, 1.0f) == GroupState::FallBack);
		GroupFacts g; g.lost = r.fallBackAt;
		m = from(s);
		CHECK(groupStep(m, g, r, 1.0f) == GroupState::FallBack);
		g.odds = 0.0f;
		CHECK(groupStep(m, g, r, 2.0f) == GroupState::FallBack);
	}
	GroupFacts f; GroupMind m = from(GroupState::Advance);
	f.odds = 3.5f;
	CHECK(groupStep(m, f, r, 1.0f) == GroupState::FallBack);
	f.odds = 2.0f; f.lost = 0.2f;
	CHECK(groupStep(m, f, r, 2.0f) == GroupState::Hold);
}

TEST_CASE("unit group: after the wait clock ended, Hold gives way to blind advance on the next step") {
	GroupRule r; GroupFacts f; GroupMind m = from(GroupState::BlindAdvance);
	m.clockEnded = true;
	f.spotted = 1; f.sinceSpotted = 0.0f;
	CHECK(groupStep(m, f, r, 1.0f) == GroupState::Advance);
	f.spotted = 0; f.sinceSpotted = r.forget;
	CHECK(groupStep(m, f, r, 2.0f) == GroupState::Hold);
	CHECK(m.holdSince == 2.0f);
	CHECK(groupStep(m, f, r, 3.0f) == GroupState::BlindAdvance);
}

TEST_CASE("unit group: the state survives the save archive and a bad byte is rejected") {
	for (GroupState s : kAll) {
		GroupMind m = from(s); m.holdSince = 12.5f; m.clockEnded = true;
		mc2::save::Archive out;
		serialize(out, m);
		REQUIRE(out.good());
		mc2::save::Archive in(out.bytes());
		GroupMind m2;
		serialize(in, m2);
		CHECK(in.finish());
		CHECK(m2.state == s); CHECK(m2.holdSince == 12.5f); CHECK(m2.clockEnded);
	}
	GroupMind m;
	mc2::save::Archive out;
	serialize(out, m);
	auto bad = out.bytes();
	bad[0] = 9;   // the state byte is first
	mc2::save::Archive in(bad);
	GroupMind m3;
	serialize(in, m3);
	CHECK_FALSE(in.good());
}
