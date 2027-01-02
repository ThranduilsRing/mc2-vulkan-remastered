// The campaign state line: order in memory is no part of the digest, and each kind of change moves only its own digest.
#include "doctest.h"

#include "campaign_state_line.h"

using namespace mc2::campaignstate;

namespace {

State sample()
{
	State s;
	s.campaign = "campaign";
	s.mission = "m1";
	s.missionNum = 1;
	s.cbills = 1000;
	s.resourcePoints = 50;
	s.units = { { "bushwacker", "prime", 0, "pilot_a", "0,0" }, { "hunchback", "hbk4g", 20, "pilot_b", "3,0" } };
	s.pilots = { "pilot_a:3:1:0:0:0:0:0", "pilot_b:2:0:0:0:0:0:0" };
	s.parts = { { "10", 2 }, { "20", 1 } };
	return s;
}

}

TEST_CASE("campaign state digest ignores the order of units, pilots and parts")
{
	State a = sample();
	State b = sample();
	std::ranges::reverse(b.units);
	std::ranges::reverse(b.pilots);
	std::ranges::reverse(b.parts);
	CHECK(digest(a) == digest(b));
}

TEST_CASE("campaign state digest moves with each change, and only its own part digest")
{
	const State base = sample();

	State unit = base;
	unit.units.push_back({ "atlas", "as7d", 0, "", "0,0" });
	CHECK(digest(unit) != digest(base));
	CHECK(unitsDigest(unit) != unitsDigest(base));
	CHECK(pilotsDigest(unit) == pilotsDigest(base));

	State money = base;
	money.cbills += 1;
	CHECK(digest(money) != digest(base));
	CHECK(unitsDigest(money) == unitsDigest(base));

	State pilot = base;
	pilot.pilots.pop_back();
	CHECK(digest(pilot) != digest(base));
	CHECK(pilotsDigest(pilot) != pilotsDigest(base));
	CHECK(unitsDigest(pilot) == unitsDigest(base));
	CHECK(partsDigest(pilot) == partsDigest(base));
}

TEST_CASE("campaign state line has a fixed prefix and no space inside a value")
{
	State s = sample();
	s.campaign = "My Campaign";
	const std::string text = line("saved", s);
	CHECK(text.starts_with("[CAMPAIGN_STATE v1] when=saved "));
	CHECK(text.find("campaign=My_Campaign ") != std::string::npos);
}

TEST_CASE("campaign state digest sees a reassigned pilot and a sub-percent loss, not the resource points")
{
	const State base = sample();

	State swapped = base;
	std::swap(swapped.units[0].pilot, swapped.units[1].pilot);
	CHECK(unitsDigest(swapped) != unitsDigest(base));

	State scratch = base;
	scratch.units[1].damage = "4,0";   // same rounded percent, one more point lost
	CHECK(unitsDigest(scratch) != unitsDigest(base));

	State points = base;
	points.resourcePoints = 0;
	CHECK(digest(points) == digest(base));
}

TEST_CASE("campaign_snapshot_ignores_transient_state: no damage text without a loss, no wounds for the dead")
{
	const std::vector<int> armor(11, 0), structure(8, 0);
	CHECK(damageText(armor, structure, 0, 0, 120, 80).empty());
	std::vector<int> hit = armor;
	hit[3] = 5;
	CHECK(!damageText(hit, structure, 0, 0, 120, 80).empty());
	CHECK(damageText(armor, structure, 1, 0, 120, 80) != damageText(armor, structure, 0, 1, 120, 80));
	CHECK(storedWounds(true, 4) == 0);
	CHECK(storedWounds(false, 4) == 4);
}

TEST_CASE("persisted_roster_changes_change_digest: parts moved between two units and a unit moved out of the lance")
{
	State base = sample();
	base.units[0].loadout = "1,2,";
	base.units[1].loadout = "3,4,";
	State moved = base;
	std::swap(moved.units[0].loadout, moved.units[1].loadout);
	CHECK(unitsDigest(moved) != unitsDigest(base));
	CHECK(partsDigest(moved) == partsDigest(base));

	State reserve = base;
	reserve.units[0].group = 1;
	CHECK(unitsDigest(reserve) != unitsDigest(base));
}
