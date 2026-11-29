// Attack goal choice: how far a cell is from the target decides whether an attacking unit may stand there.
// Owner 11-28 (mc2_02 kiting): player mechs ordered to attack walked to cells beyond their longest weapon and circled. The stock
// goal map gave every out-of-range cell the same flat penalty, and only out to ring 29, so when the optimal ring was water the
// unit picked the out-of-range cell nearest itself, and the 61x61 window's corners (up to ~360 m) carried no penalty at all.
#pragma once

namespace mc2::attack_goal {

// Base penalty for a cell the longest weapon cannot reach, plus a per-cell gradient so a nearer cell always outweighs the
// one-point-per-cell travel cost and the unit closes on the target when its optimal ring is blocked.
inline constexpr long kOutOfRangeBase = 500;
inline constexpr long kOutOfRangePerCell = 25;

// Weight subtracted from a goal-map cell `distCells` cells from the target for a unit whose longest weapon reaches
// `maxRangeCells` cells. Cells within range carry no penalty.
constexpr long outOfRangePenalty(float distCells, float maxRangeCells) {
    if (distCells <= maxRangeCells) return 0;
    return kOutOfRangeBase + static_cast<long>(static_cast<float>(kOutOfRangePerCell) * (distCells - maxRangeCells));
}

// A range-delta repath normally forces the unit off its current cell. A unit whose weapons already reach the target and that is
// only farther than its optimal range keeps its cell as a candidate, so it holds and fires instead of shuffling between cells.
constexpr bool forceNewCell(float rangeDelta, bool weaponsInRange) {
    return !(rangeDelta > 0.0f && weaponsInRange);
}

} // namespace mc2::attack_goal
