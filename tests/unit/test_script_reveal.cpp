// tests/unit/test_script_reveal.cpp
#include "doctest.h"
#include "../../code/script_reveal.h"

TEST_CASE("script reveal: radius <= 10 never probes and each cell probes once per mission") {
	script_reveal::ProbeCells cells;
	CHECK_FALSE(cells.wantsProbe(10.0f));
	CHECK_FALSE(cells.wantsProbe(0.0f));
	CHECK(cells.wantsProbe(10.1f));
	CHECK(cells.claim(1, 2));
	CHECK_FALSE(cells.claim(1, 2));
	CHECK(cells.claim(1, 3));
}

TEST_CASE("script reveal: a new mission probes a cell again whatever the scenario time") {
	script_reveal::beginMission();
	auto& cells = script_reveal::missionProbeCells();
	CHECK(cells.claim(1, 2));
	CHECK_FALSE(cells.claim(1, 2));
	script_reveal::beginMission();
	CHECK(cells.claim(1, 2));
	script_reveal::beginMission();
}
