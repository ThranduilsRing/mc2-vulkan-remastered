// Developer keys in a match: which ones are refused, and one log row per press.
#include "doctest.h"
#include "../../code/match_keys.h"

#include <set>

using namespace mc2::match;

TEST_CASE("match keys: every key that changes the simulation is refused in a match")
{
	for (DevKey key : {DevKey::Collisions, DevKey::Sensors, DevKey::MissionSave, DevKey::MissionLoad, DevKey::Resources,
	                   DevKey::NeverEnd, DevKey::KillEnemies, DevKey::CheatWin, DevKey::CheatLose, DevKey::StopSteps,
	                   DevKey::RepairTarget, DevKey::DisableTarget, DevKey::DamageSelected, DevKey::RecalcWater}) {
		CAPTURE(row(key).id);
		CHECK_FALSE(allowed(key, true));
		CHECK(allowed(key, false));
	}
}

TEST_CASE("match keys: a key that only changes the picture works in a match")
{
	CHECK(allowed(DevKey::CameraAngle, true));
	CHECK(allowed(DevKey::FrameRate, true));
}

TEST_CASE("match keys: the table is in the order of the enum and every word is used once")
{
	std::set<std::string_view> ids;
	for (std::size_t i = 0; i < devKeys.size(); ++i) {
		CAPTURE(i);
		CHECK(static_cast<std::size_t>(devKeys[i].key) == i);
		CHECK_FALSE(devKeys[i].id.empty());
		CHECK(ids.insert(devKeys[i].id).second);
	}
}

TEST_CASE("match keys: a held key writes one row, a second press writes another")
{
	PressLog log;
	CHECK(log.first(DevKey::Sensors, 0.0));
	CHECK(log.first(DevKey::Collisions, 0.0));   // keys do not share the row
	for (int frame = 1; frame <= 100; ++frame) CHECK_FALSE(log.first(DevKey::Sensors, frame / 30.0));
	CHECK(log.first(DevKey::Sensors, 100 / 30.0 + 0.5));
	CHECK(log.first(DevKey::Sensors, 1.0));      // the clock started again
}

TEST_CASE("match keys: with developer keys off only win and lose act, outside a match")
{
	for (const DevKeyRow& r : devKeys) {
		CAPTURE(r.id);
		CHECK(allowed(r.key, false, false) == (r.key == DevKey::CheatWin || r.key == DevKey::CheatLose));
		CHECK_FALSE(allowed(r.key, true, false));
		CHECK(allowed(r.key, false, true));
	}
	CHECK(allowed(DevKey::ShadowSoftness, true, true));
}

TEST_CASE("match keys: a match never has a keyboard unit, and neither does play without developer keys")
{
	for (int authored : {0, 1, 2, 3}) {
		for (bool match : {false, true})
			for (bool devKeys : {false, true}) {
				CAPTURE(authored);
				const int got = controlFor(authored, match, devKeys);
				if (authored != kKeyboardControl) CHECK(got == authored);
				else CHECK((got == kKeyboardControl) == (!match && devKeys));
			}
	}
}

TEST_CASE("match keys: a match started with -rps on one side has the mission's own points on both")
{
	CHECK(resourcePointsFor(5000, 99000, true) == 5000);
	CHECK(resourcePointsFor(5000, -1, true) == 5000);
	CHECK(resourcePointsFor(5000, 99000, false) == 99000);
	CHECK(resourcePointsFor(5000, -1, false) == 5000);
}
