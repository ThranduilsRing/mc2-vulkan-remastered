// Runs a mission load so that a refusal (mclib/load_abort.h) or an exception ends it with a reason instead of the
// process. Header only: the unit test drives it without the game.
#pragma once
#include "../mclib/load_abort.h"
#include "../Gates/own/MC2_LOAD_ABORT.h"
#include <cstdio>
#include <exception>
#include <new>
#include <optional>
#include <stdexcept>

namespace mc2 {

// Fixed buffer: the reason of an out-of-memory load must not need memory.
struct LoadFailure {
	char reason[192];
};

// The load-progress art is drawn while progress is inside (0, 100); only Mission::start leaves that window, and an ended load never gets there.
// 1000 is the multiplayer waiting state and stays.
inline float progressAfterAbortedLoad(float progress) { return progress > 0.0f && progress < 100.0f ? 0.0f : progress; }

// nullopt: the load finished, or the gate is off and the load ran as it always did (no try, no scope).
template <class Load>
std::optional<LoadFailure> guardedMissionLoad(Load&& load) {
	if (!gate::get<"MC2_LOAD_ABORT">()) {
		load();
		return std::nullopt;
	}
	LoadFailure failure{};
	const auto note = [&](const char* text) { std::snprintf(failure.reason, sizeof(failure.reason), "%s", text ? text : "unknown"); };
	try {
		load_abort::Scope scope;
		load();
		return std::nullopt;
	} catch (const load_abort::Refusal& refusal) {
		note(refusal.reason);
	} catch (const std::bad_alloc&) {
		note("out of memory");
	} catch (const std::length_error& error) {
		note(error.what());
	} catch (const std::exception& error) {
		note(error.what());
	}
	return failure;
}

}
