#pragma once
// Pure mover sim rules pulled out of their call sites so tests/unit/test_mover_sim_rules.cpp can pin them.
#include <cmath>

namespace mc2::mover_sim {

// Pivot turn for one frame: the wanted turn, limited to +-maxRate (maxRate >= 0). mech_move.cpp forward pivot.
inline float clampPivotTurn(float turnRate, float maxRate)
{
	if (std::fabs(turnRate) > maxRate) {
		if (turnRate > 0)
			turnRate = maxRate;
		else
			turnRate = -maxRate;
	}
	return turnRate;
}

}
