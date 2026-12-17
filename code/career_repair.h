#pragma once
// code/career_repair.h -- GAMEPLAY-18.14 (career C6): repair fees at a career debrief. Pure rule, engine-free.
// A career contract pays for the damage its mechs took: every armor point and every internal-structure point lost on the player's
// BattleMechs at mission end. The fee rides in the contract's Result (Result::fees) and is taken from the logistics C-bills ONCE at
// settle (settlementDelta = bonus - fees; B decision 1: one money source). Career only: a stock campaign mission end never computes it.
// Read-only on the sim (the debrief reads armor and structure after the mission ended), so determinism:mc2_01 cannot move.
#include "career_state.h"
#include <algorithm>
#include <cmath>
#include <span>

namespace mc2::career {
inline constexpr long cbillsPerArmorPoint = 100;       // original numbers, not from any MechWarrior/BattleTech table
inline constexpr long cbillsPerStructurePoint = 300;
struct MechDamage { double armorLost = 0, structureLost = 0; };   // points lost, summed over the mech's locations (never negative)
inline long repairFee(std::span<const MechDamage> mechs) {
    double fee = 0;
    for (const auto& m : mechs)
        fee += std::round(std::max(0.0, m.armorLost)) * static_cast<double>(cbillsPerArmorPoint) +   // std::round: `long` is 32-bit
               std::round(std::max(0.0, m.structureLost)) * static_cast<double>(cbillsPerStructurePoint);
    return fee >= static_cast<double>(maxFee) ? maxFee : static_cast<long>(fee);
}
}
