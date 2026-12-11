// INFRA-29: scenario-verb argument parsing (code/uicmd_verb_args.h). Pure, offline.
#include "doctest.h"
#include "../../code/uicmd_verb_args.h"

using namespace uicmd_verb;

TEST_CASE("verb ids: whole-token integers only") {
	CHECK(parseId("32289") == 32289);
	CHECK(parseId("-5") == -5);
	CHECK_FALSE(parseId("").has_value());
	CHECK_FALSE(parseId("off").has_value());
	CHECK_FALSE(parseId("12x").has_value());
	CHECK_FALSE(parseId("nearest").has_value());
}

TEST_CASE("walk-unit-offscreen args: comma and space forms") {
	auto a = parseWalkArgs("513 -3500,6300");
	REQUIRE(a.has_value());
	CHECK(a->unit == "513");
	CHECK(a->x == doctest::Approx(-3500.0f));
	CHECK(a->y == doctest::Approx(6300.0f));
	auto b = parseWalkArgs("Raven 10.5 20.25");
	REQUIRE(b.has_value());
	CHECK(b->unit == "Raven");
	CHECK(b->x == doctest::Approx(10.5f));
	CHECK(b->y == doctest::Approx(20.25f));
	CHECK_FALSE(parseWalkArgs("513").has_value());
	CHECK_FALSE(parseWalkArgs("513 12").has_value());
	CHECK_FALSE(parseWalkArgs("").has_value());
}
