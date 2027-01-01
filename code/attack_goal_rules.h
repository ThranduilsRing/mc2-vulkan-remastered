// Attack goal choice: how far a cell is from the target decides whether an attacking unit may stand there.
// Owner 11-28 (mc2_02 kiting): player mechs ordered to attack walked to cells beyond their longest weapon and circled. The stock
// goal map gave every out-of-range cell the same flat penalty, and only out to ring 29, so when the optimal ring was water the
// unit picked the out-of-range cell nearest itself, and the 61x61 window's corners (up to ~360 m) carried no penalty at all.
#pragma once
#include <algorithm>
#include <cmath>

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

// Goal-map row and column of an optimal-ring offset around the goal cell. Each axis uses its own origin: the row the row
// origin, the column the column origin (a goal whose row and column origin differ once took both from the row origin).
struct GoalMapCell { long row; long col; };
constexpr GoalMapCell optimalRingCell(const int goalCell[2], const int mapCellUL[2], long offsetRow, long offsetCol) {
    return { goalCell[0] - mapCellUL[0] + offsetRow, goalCell[1] - mapCellUL[1] + offsetCol };
}

inline float maneuverRange(float distance, float preferred, float minimum, float maximum,
                           float enemyRange, float step, bool hot) {
    const float ideal = maximum > enemyRange + step ? std::max(preferred, enemyRange + step) : preferred;
    // A two-step band lets successive lateral steps complete without reversing the radial correction.
    const float desired = hot || (maximum < enemyRange && distance <= maximum)
        ? std::max(ideal, distance + step) : std::clamp(distance, ideal - step, ideal + step);
    return std::clamp(desired, minimum, maximum);
}

inline float maneuverScore(float rangeError, float orbitProgress, float step,
                           bool firingLine, bool exposed, bool nearbyPeek, bool hot, bool currentlyExposed) {
    float score = orbitProgress - rangeError;
    if (firingLine) score += hot ? 0.0f : 2.0f * step;
    if (!exposed && (firingLine || nearbyPeek) && (hot || currentlyExposed)) score += 3.0f * step;
    return score;
}

inline float hitAndRunRange(float distance, float preferred, float step, bool hot) {
    return distance + (hot || distance <= preferred ? step : -step);
}

} // namespace mc2::attack_goal
