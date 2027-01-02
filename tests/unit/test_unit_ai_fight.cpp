#include "doctest.h"
#include "unit_ai_fight.h"

using namespace mc2::unit_ai_fight;

namespace {
Hit hit(int side, std::uint64_t attacker, std::uint64_t victim, float distance, float at) {
	return {side, 1 - side, attacker, victim, 10.0f, distance, at};
}
Fight sixHits() {
	Fight f;
	f.add(hit(0, 1, 100, 100, 0));    // alone on 100
	f.add(hit(1, 2, 100, 100, 1));    // 1 and 2 inside the window
	f.add(hit(0, 1, 100, 100, 2));    // still both
	f.add(hit(1, 3, 101, 100, 0));
	f.add(hit(1, 3, 101, 100, 1));
	f.add(hit(1, 3, 101, 100, 20));
	return f;
}
}

TEST_CASE("unit fight: one on one counts the hits no second attacker shared") {
	const Fight f = sixHits();
	CHECK(f.oneOnOne() == doctest::Approx(4.0f / 6.0f));
	CHECK(Fight{}.oneOnOne() == 0.0f);
}

TEST_CASE("unit fight: mean range is the mean of the hit distances") {
	Fight f;
	for (float d : {100.0f, 200.0f, 300.0f}) f.add(hit(0, 1, 2, d, 0));
	CHECK(f.meanRange() == doctest::Approx(200.0f));
	CHECK(Fight{}.meanRange() == 0.0f);
}

TEST_CASE("unit fight: the winner is the side with something left") {
	Fight f;
	f.end(10, 0, 1, 0, 4, 4); CHECK(f.winner() == 'B');
	f.end(10, 1, 0, 4, 0, 4); CHECK(f.winner() == 'A');
	f.end(600, 1, 1, 3, 2, 4); CHECK(f.winner() == 'N');
	f.end(10, 0, 0, 0, 0, 4); CHECK(f.winner() == 'N');
}

TEST_CASE("unit fight: the result line") {
	Fight f = sixHits();
	f.end(123.0f, 0.5f, 0.0f, 2, 0, 4);
	const std::string line = f.line(7);
	CHECK(line == "[UNIT_AI_FIGHT v1] seed=7 winner=A seconds=123.0 lostA=2 lostB=4 leftA=0.500 leftB=0.000 oneOnOne=0.667 meanRange=100.0 hits=6");
	for (const char* key : {"seed=", "winner=", "seconds=", "lostA=", "lostB=", "leftA=", "leftB=", "oneOnOne=", "meanRange=", "hits="}) {
		const auto at = line.find(key);
		CHECK(at != std::string::npos);
		CHECK(line.find(key, at + 1) == std::string::npos);
	}
}
