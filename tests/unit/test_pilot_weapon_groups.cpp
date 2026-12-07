// Trigger paths: code/pilot_weapon_groups.h, code/pilot_journal.h.
#include "pilot_weapon_groups.h"
#include "pilot_journal.h"
#include "doctest.h"
#include <vector>

using namespace mc2::pilot;

namespace {
// Two lasers, one autocannon, one missile rack.
GroupSet loadout() { const std::uint8_t k[4] = {kEnergy, kEnergy, kBallistic, kMissile}; return makeGroupSet(k, 4); }
std::vector<int> fireList(const GroupSet& s, std::uint8_t held, bool alpha) { int o[kMaxWeapons]; const int n = groupFireList(s, held, alpha, o); return std::vector<int>(o, o + n); }
}

TEST_CASE("pilot groups default by weapon kind") {
	const GroupSet s = loadout();
	CHECK(fireList(s, 1, false) == std::vector<int>{0, 1});
	CHECK(fireList(s, 2, false) == std::vector<int>{2});
	CHECK(fireList(s, 4, false) == std::vector<int>{3});
	CHECK(fireList(s, 8, false).empty());
	CHECK(fireList(s, 0, false).empty());
	CHECK(fireList(s, 0, true) == std::vector<int>{0, 1, 2, 3});   // alpha strike = everything, no button needed
}

TEST_CASE("pilot groups: toggling membership moves a weapon between groups and into several") {
	GroupSet s = loadout();
	applyOps(s, kOpHighlightNext | opToggleMember(0) | opToggleMember(3));   // weapon 1 leaves group 1, joins group 4
	CHECK(fireList(s, 1, false) == std::vector<int>{0});
	CHECK(fireList(s, 8, false) == std::vector<int>{1});
	applyOps(s, opToggleMember(1));                                          // and also joins group 2
	CHECK(fireList(s, 2, false) == std::vector<int>{1, 2});
	CHECK(fireList(s, 3, false) == std::vector<int>{0, 1, 2});   // two groups held: union, each weapon once
}

TEST_CASE("pilot groups: highlight wraps and defaults restore") {
	GroupSet s = loadout();
	applyOps(s, kOpHighlightPrev);
	CHECK(s.highlight == 3);
	applyOps(s, kOpHighlightNext);
	CHECK(s.highlight == 0);
	applyOps(s, opToggleMember(2) | opToggleChain(0));
	applyOps(s, kOpResetDefaults);
	CHECK(fireList(s, 4, false) == std::vector<int>{3});
	CHECK(s.chain == 0);
}

TEST_CASE("pilot chain fire cycles members in order and skips non-members") {
	GroupSet s = loadout();
	applyOps(s, opToggleChain(0));
	CHECK(fireList(s, 1, false).empty());           // a chain group does not group-fire
	int o[kMaxWeapons];
	CHECK(chainCandidates(s, 0, o) == 2); CHECK(o[0] == 0); CHECK(o[1] == 1);
	chainFired(s, 0, 0, 10);
	CHECK(chainCandidates(s, 0, o) == 2); CHECK(o[0] == 1); CHECK(o[1] == 0);   // next after the last one fired
	chainFired(s, 0, 1, 16);
	CHECK(chainCandidates(s, 0, o) == 2); CHECK(o[0] == 0);   // wraps
	CHECK(chainCandidates(s, 1, o) == 1); CHECK(o[0] == 2);
}

TEST_CASE("pilot chain delay: a held group waits, a fresh press does not") {
	GroupSet s = loadout();
	chainFired(s, 0, 0, 100);
	CHECK_FALSE(chainDue(s, 0, 100 + kChainDelayTicks - 1, false));
	CHECK(chainDue(s, 0, 100 + kChainDelayTicks, false));
	CHECK(chainDue(s, 0, 101, true));
}

TEST_CASE("pilot groups: loadout match and the weapon cap") {
	GroupSet s = loadout();
	const std::uint8_t same[4] = {kEnergy, kEnergy, kBallistic, kMissile}, diff[4] = {kEnergy, kEnergy, kEnergy, kMissile};
	CHECK(sameLoadout(s, same, 4));
	CHECK_FALSE(sameLoadout(s, diff, 4));
	CHECK_FALSE(sameLoadout(s, same, 3));
	std::uint8_t many[40] = {};
	CHECK(makeGroupSet(many, 40).n == kMaxWeapons);
	GroupSet empty = makeGroupSet(many, 0);
	applyOps(empty, kOpHighlightNext | opToggleMember(0));   // no weapons: ops are inert
	CHECK(empty.n == 0);
}

TEST_CASE("pilot journal carries weapon ops and still reads rows from before weapon groups") {
	TickInput t;
	t.wops = opToggleChain(2) | kOpHighlightNext;
	t.held.fireGroups = 8;
	CHECK_FALSE(isIdle(t));
	const auto d = decodeTick(encodeTick(t));
	REQUIRE(d);
	CHECK(d->wops == t.wops);
	CHECK(d->held.fireGroups == 8);
	const auto old = decodeTick("1 3 0 0 0 0 0");   // 7-token row of an older recording
	REQUIRE(old);
	CHECK(old->wops == 0);
	CHECK(old->held.fullStop);
}
