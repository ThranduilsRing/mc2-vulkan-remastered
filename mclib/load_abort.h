// A mission load that cannot go on: the places that know a load is beyond repair call refuse(); the guard around the
// load (code/mission_load_guard.h) turns it into a reason for the player. Pure: no game headers, no allocation on the
// refusal path, so an out-of-memory load can still report.
#pragma once

namespace mc2::load_abort {

// The reason points at a string that outlives the throw (a literal).
struct Refusal {
	const char* reason;
};

namespace detail {
inline int& depth() {
	thread_local int d = 0;
	return d;
}
}

// A guard is open on this thread, so refuse() ends the load instead of returning.
inline bool active() { return detail::depth() > 0; }

class Scope {
public:
	Scope() { ++detail::depth(); }
	~Scope() { --detail::depth(); }
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;
};

// Leaves the load when a guard is open; returns at once otherwise, and the caller keeps its own way of failing.
inline void refuse(const char* reason) {
	if (active())
		throw Refusal{reason};
}

}
