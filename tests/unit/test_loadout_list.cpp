// tests/unit/test_loadout_list.cpp
//
// 1090: a mech's loadout list names its sensor and its ECM once. An installed sensor/ECM is listed by
// setComponents(); the extra line is only for built-in electronics that are not installed components.
#include "doctest.h"
#include "loadout_list_lines.h"

using namespace mc2::loadout_list;

namespace {
// Lines naming the sensor / ECM: the installed component line (if any) plus the extra line.
int sensorLines(bool sensorInstalled, bool ecmInstalled, std::optional<int> s, std::optional<int> e) {
	return (sensorInstalled ? 1 : 0) + (electronicsExtraLines(sensorInstalled, ecmInstalled, s, e).sensorId > 0 ? 1 : 0);
}
int ecmLines(bool sensorInstalled, bool ecmInstalled, std::optional<int> s, std::optional<int> e) {
	return (ecmInstalled ? 1 : 0) + (electronicsExtraLines(sensorInstalled, ecmInstalled, s, e).ecmId > 0 ? 1 : 0);
}
}

TEST_CASE("loadout list: installed sensor is not listed twice") {
	CHECK(sensorLines(true, false, 13, std::nullopt) == 1);
	CHECK(ecmLines(true, false, 13, std::nullopt) == 0);
}
TEST_CASE("loadout list: built-in sensor keeps its one line") {
	CHECK(sensorLines(false, false, 13, std::nullopt) == 1);
}
TEST_CASE("loadout list: installed ECM is not listed twice") {
	CHECK(ecmLines(true, true, 13, 20) == 1);
	CHECK(sensorLines(true, true, 13, 20) == 1);
}
TEST_CASE("loadout list: built-in ECM keeps its one line") {
	CHECK(ecmLines(false, false, 13, 20) == 1);
	CHECK(sensorLines(false, false, 13, 20) == 1);
}
TEST_CASE("loadout list: neither sensor nor ECM") {
	CHECK(electronicsExtraLines(false, false, std::nullopt, std::nullopt).sensorId == 0);
	CHECK(electronicsExtraLines(false, false, std::nullopt, std::nullopt).ecmId == 0);
}
TEST_CASE("loadout list: sensor taken out in the mech lab has no line") {
	// explicit electronics, no sensor component: getSensorID() is nullopt
	CHECK(sensorLines(false, false, std::nullopt, std::nullopt) == 0);
}
TEST_CASE("loadout list: no count in front of sensor, ECM; jump jets") {
	CHECK_FALSE(lineShowsCount(false, true, false));
	CHECK_FALSE(lineShowsCount(false, false, true));
	CHECK_FALSE(lineShowsCount(true, false, false));
	CHECK(lineShowsCount(false, false, false));
}
