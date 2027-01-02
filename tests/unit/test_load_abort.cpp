// A mission load that cannot finish ends with a reason when MC2_LOAD_ABORT is on, and is untouched when it is off.
#include "doctest.h"
#include "Gates/gate_cold.h"
#include "code/mission_load_guard.h"

#include <cstring>
#include <stdexcept>
#include <thread>

TEST_CASE("guardedMissionLoad: a refusal ends the load with its reason")
{
	mc2::gate::ScopedOverride<"MC2_LOAD_ABORT"> on("1");
	bool reachedAfter = false;
	const auto failure = mc2::guardedMissionLoad([&] {
		mc2::load_abort::refuse("bad table");
		reachedAfter = true;
	});
	REQUIRE(failure.has_value());
	CHECK(std::strstr(failure->reason, "bad table") != nullptr);
	CHECK_FALSE(reachedAfter);
}

TEST_CASE("guardedMissionLoad: gate off keeps the load as it was")
{
	mc2::gate::ScopedOverride<"MC2_LOAD_ABORT"> off("0");
	bool reachedAfter = false;
	const auto failure = mc2::guardedMissionLoad([&] {
		mc2::load_abort::refuse("bad table");
		reachedAfter = true;
	});
	CHECK_FALSE(failure.has_value());
	CHECK(reachedAfter);
}

TEST_CASE("guardedMissionLoad: exceptions become reasons and a refusal is this thread's only")
{
	mc2::gate::ScopedOverride<"MC2_LOAD_ABORT"> on("1");
	const auto length = mc2::guardedMissionLoad([] { throw std::length_error("vector too long"); });
	REQUIRE(length.has_value());
	CHECK(std::strstr(length->reason, "too long") != nullptr);
	const auto memory = mc2::guardedMissionLoad([] { throw std::bad_alloc(); });
	REQUIRE(memory.has_value());
	CHECK(std::strstr(memory->reason, "memory") != nullptr);

	bool otherThreadReturned = false;
	const auto none = mc2::guardedMissionLoad([&] {
		std::thread other([&] {
			mc2::load_abort::refuse("not for this thread");   // no scope here: returns
			otherThreadReturned = true;
		});
		other.join();
	});
	CHECK_FALSE(none.has_value());
	CHECK(otherThreadReturned);
}

TEST_CASE("an ended load leaves the load-progress window, the match waiting state stays")
{
	for (const float progress : {9.0f, 10.0f, 99.0f})
		CHECK(mc2::progressAfterAbortedLoad(progress) == 0.0f);
	CHECK(mc2::progressAfterAbortedLoad(0.0f) == 0.0f);
	CHECK(mc2::progressAfterAbortedLoad(1000.0f) == 1000.0f);
}

TEST_CASE("guardedMissionLoad: a retry after a partly done load starts clean")
{
	mc2::gate::ScopedOverride<"MC2_LOAD_ABORT"> on("1");
	int steps = 0;
	const auto first = mc2::guardedMissionLoad([&] {
		++steps;
		mc2::load_abort::refuse("half done");
		++steps;
	});
	CHECK(first.has_value());
	CHECK_FALSE(mc2::load_abort::active());
	steps = 0;
	const auto second = mc2::guardedMissionLoad([&] { steps = 2; });
	CHECK_FALSE(second.has_value());
	CHECK(steps == 2);
}
