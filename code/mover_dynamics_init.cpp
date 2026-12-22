// MoverDynamics::init() on its own so the unit tests link the real body (its memset is the Turkina torso-garbage fix).
#include <cstring>
#include "mover.h"

void MoverDynamics::init (void) {

	type = DYNAMICS_BASE;
	std::memset(&max, 0, sizeof(max));   // the limits were left uninitialised: a type whose chassis csv is never read (stub or missing csv) kept heap garbage (torso limit 1.9e9, rate 1385) and its mech's torso angle ran to -1.1e9 (owner's Turkina, 12-20)
}
