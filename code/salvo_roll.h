#pragma once
// Per-missile hit rolls for a missile rack (OWNER-FB-1218). The first missile uses the weapon's existing hit roll; every further
// missile draws one more roll from the simulation stream, in index order, so the draw count depends only on the weapon.
#include <algorithm>
#include <cstdint>
#include <cmath>
#include "../mclib/math/sim_math.h"

namespace mc2::combat {

struct SalvoRoll { int hits = 0; };

// firstRoll: the shot's own 0..99 roll (missile 0). draw100: callable returning the next 0..99 roll from the sim stream.
template <class Draw>
inline SalvoRoll rollSalvo(long firstRoll, long attackChance, int rack, Draw&& draw100)
{
    SalvoRoll out;
    if (rack < 1) return out;
    if (firstRoll < attackChance) ++out.hits;
    for (int i = 1; i < rack; ++i)
        if (draw100() < attackChance) ++out.hits;
    return out;
}

// Which missile indices hit: spread evenly over the rack so the visual interleave does not depend on which roll hit.
// Bit 0 is set whenever hits > 0 (the head bolt of a hitting salvo is a hit); popcount == hits.
inline uint64_t spreadMask(int hits, int rack)
{
    if (rack < 1 || hits < 1) return 0;
    rack = std::min(rack, 64);
    hits = std::min(hits, rack);
    uint64_t mask = 0;
    for (int i = 0; i < rack; ++i) {
        const int lo = (i * hits + rack - 1) / rack;
        const int hi = ((i + 1) * hits + rack - 1) / rack;
        if (hi > lo) mask |= uint64_t{1} << i;
    }
    return mask;
}

// Where missile `index` (1..rack-1; the head bolt carries the stock connect) of a rolled salvo goes. planHits < 0: no plan (stock).
// A missile that rolled a miss never goes back to the target, whatever the line of sight to its miss point says.
enum class SalvoRoute { Stock, MissPoint, FullMissScatter };
inline SalvoRoute routeFor(int planHits, int rack, int index, bool hasDest, bool hasTargetPoint)
{
    if (planHits > 0 && !((spreadMask(planHits, rack) >> index) & 1u)) return SalvoRoute::MissPoint;
    if (planHits == 0 && !hasDest && hasTargetPoint) return SalvoRoute::FullMissScatter;
    return SalvoRoute::Stock;
}

// Where a missile's connect() goes, from its route: the single decision splitSalvo executes. A MissPoint route without a valid
// point falls through to the stock destination (target if the head connected to one, else the head's target position).
enum class SalvoDest { MissPoint, Scatter, Target, TargetPosition };
inline SalvoDest destFor(int planHits, int rack, int index, bool hasDest, bool hasTargetPoint, bool missPointValid)
{
    const SalvoRoute route = routeFor(planHits, rack, index, hasDest, hasTargetPoint);
    if (route == SalvoRoute::MissPoint && missPointValid) return SalvoDest::MissPoint;
    if (route == SalvoRoute::FullMissScatter) return SalvoDest::Scatter;
    return hasDest ? SalvoDest::Target : SalvoDest::TargetPosition;
}

// The stock miss point beside the centre: the first of four compass candidates (radius out) the shooter can see, else the last one.
// All four blocked: the last candidate stands (terrain or obstruction takes the rocket there); never a fallback to the target.
// los(x, y) -> bool is called in order and may stop early; no RNG.
struct MissCandidate { float x = 0.0f; float y = 0.0f; };
template <class Los>
inline MissCandidate pickMissPoint(float centreX, float centreY, float radius, Los&& los)
{
    static constexpr float kStep[4][2] = {{1.0f, 0.0f}, {-1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, -1.0f}};
    MissCandidate at;
    for (const auto& step : kStep) {
        at = {centreX + step[0] * radius, centreY + step[1] * radius};
        if (los(at.x, at.y)) break;
    }
    return at;
}

// Fixed ground scatter (world units) for missile i of a missed salvo: golden-angle spiral, radius 6..14. No RNG.
struct ScatterOffset { float x = 0.0f; float y = 0.0f; };
inline ScatterOffset scatterOffset(int i)
{
    constexpr float kGolden = 2.39996323f;
    const float radius = 6.0f + 8.0f * static_cast<float>(i % 8) / 7.0f;
    const float angle = kGolden * static_cast<float>(i + 1);
    // Simulation maths, not the system's cosf/sinf: the offset is added to a hashed target point, and two systems (or one
    // Windows build under another C runtime) may round those differently in the last bit. The unit test pins all 38 values.
    return {radius * mc2::sim::math::cos(angle), radius * mc2::sim::math::sin(angle)};
}

} // namespace mc2::combat
