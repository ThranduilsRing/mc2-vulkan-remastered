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

// A part placed destroyed goes to shutdown (waits to be joined) or disabled. In the legacy MPlayer session layer (MC2_MULTIPLAYER builds)
// Commander::home is this PC's own commander, so the same part would take a different branch on each PC: there every destroyed part takes
// the one (disabled) branch. The lockstep match runs with MPlayer null and is unchanged.
constexpr bool destroyedPartShutsDown(bool multiplayer, long partCommander, long homeCommander)
{
    return !multiplayer && partCommander == homeCommander;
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

// A placed object's terrain block and the vertex inside it (blocks of 20 x 20 vertices). A tile outside the block table
// (a map made smaller after placing, or the strip a side that is no multiple of 20 leaves) goes to the nearest edge block:
// any other index writes past Terrain::objBlockInfo. inside is false when the tile is off the map.
struct ObjectBlock { long block = 0, vertex = 0; bool inside = true; };
constexpr ObjectBlock objectBlock(int tileRow, int tileCol, long mapSide, long blocksSide)
{
    const auto clamp = [](long v, long lo, long hi) { return v < lo ? lo : (v > hi ? hi : v); };
    ObjectBlock out;
    out.inside = tileCol >= 0 && tileRow >= 0 && tileCol < mapSide && tileRow < mapSide;
    const long blockI = clamp(tileCol / 20, 0, blocksSide - 1), blockJ = clamp(tileRow / 20, 0, blocksSide - 1);
    out.block = blockJ * blocksSide + blockI;
    out.vertex = clamp(tileRow - blockJ * 20, 0, 19) * 20 + clamp(tileCol - blockI * 20, 0, 19);
    return out;
}

} // namespace mc2::mission_input
