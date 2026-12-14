#pragma once
// Pure range checks for values read from mission FIT files and test-fixture command lines.
#include <cmath>

namespace mc2::mission_input {

// A part's Pilot= is 0 (none) or a 1-based index into the MAX_WARRIORS-sized warrior table whose slot is populated.
// Anything else is a bad mod/crafted FIT: Mover::setPilotHandle would index outside the table or dereference null.
constexpr bool pilotHandleUsable(long handle, long tableSize, bool slotPopulated)
{
    if (handle == 0) return true;
    return handle > 0 && handle < tableSize && slotPopulated;
}

// Test-fixture "hurt"/"wound" amounts: finite, non-negative and bounded.
inline bool fixtureAmountOk(float amount, float maxAmount)
{
    return std::isfinite(amount) && amount >= 0.0f && amount <= maxAmount;
}

// Test-fixture team ids: -1 (use home) or 0 <= team < teamCount.
constexpr bool fixtureTeamOk(int team, int teamCount)
{
    return team >= -1 && team < teamCount;
}

} // namespace mc2::mission_input
