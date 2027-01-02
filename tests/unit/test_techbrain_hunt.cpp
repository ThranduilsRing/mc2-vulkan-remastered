// Trigger: code/techbrain_hunt.h (hunter lance rules).
#include "doctest.h"

#include "techbrain_hunt.h"

#include <vector>

using namespace mc2::techbrain;

TEST_CASE("unit hunter goal: marked first, then value, then the lower wid") {
	std::vector<Prey> p{{1, 40, false, false}, {2, 90, false, false}, {3, 60, false, false}};
	CHECK(huntGoal(p) == 2);
	p[1].gone = true;
	CHECK(huntGoal(p) == 3);
	p[0].gone = p[2].gone = true;
	CHECK(huntGoal(p) == 0);
	std::vector<Prey> m{{1, 40, true, false}, {2, 90, false, false}};
	CHECK(huntGoal(m) == 1);
	m[0].gone = true;
	CHECK(huntGoal(m) == 2);
	std::vector<Prey> t{{7, 90, false, false}, {3, 90, false, false}};
	CHECK(huntGoal(t) == 3);
}

TEST_CASE("unit hunter shooting: the goal always, others near or after a hit on a hunter") {
	CHECK(huntMayShoot(2, 1, 149.0f, 99.0f));
	CHECK_FALSE(huntMayShoot(2, 1, 151.0f, 99.0f));
	CHECK(huntMayShoot(2, 1, 151.0f, 4.0f));
	CHECK_FALSE(huntMayShoot(2, 1, 151.0f, 6.0f));
	CHECK(huntMayShoot(1, 1, 900.0f, 99.0f));
}

TEST_CASE("unit hunter leaves on a dead commander or half the strength lost") {
	CHECK_FALSE(huntLeaves(false, 0.49f));
	CHECK(huntLeaves(false, 0.5f));
	CHECK(huntLeaves(true, 0.1f));
}

TEST_CASE("unit hunter cover: a steady unit takes the attacker of the nearest retreating friend") {
	std::vector<Friend> f{{1, 250, true, 5}, {2, 120, true, 0}, {3, 320, true, 9}};
	CHECK(coverTarget(true, f) == 5);
	CHECK(coverTarget(false, f) == 0);
}
