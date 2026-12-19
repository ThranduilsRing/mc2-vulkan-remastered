#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include "save_archive.h"
template<class MoverState>
void combatMoverFields(mc2::save::Archive& state, MoverState& mover) {
    state(mover.numWeapons, mover.numAmmos, mover.numAmmoTypes);
    for (int w = mover.numOther; w < mover.numOther + mover.numWeapons; ++w)
        state(mover.inventory[w].readyTime, mover.inventory[w].amount, mover.inventory[w].disabled, mover.inventory[w].health);   // isWeaponReady reads disabled
    for (int a = mover.numOther + mover.numWeapons; a < mover.numOther + mover.numWeapons + mover.numAmmos; ++a)
        state(mover.inventory[a].amount);
    for (int a = 0; a < mover.numAmmoTypes; ++a)
        state(mover.ammoTypeTotal[a].curAmount);
    // Per-location armor and internal structure (where-24): Mover has no getDamageLevel override, so the object hp in the hash
    // stays 1.0 and a hit that only moves armor or IS was invisible to sim_determinism. Counts bounded by the arrays.
    int armorCount = std::clamp(static_cast<int>(mover.numArmorLocations), 0, static_cast<int>(std::size(mover.armor)));
    int bodyCount = std::clamp(static_cast<int>(mover.numBodyLocations), 0, static_cast<int>(std::size(mover.body)));
    state(armorCount, bodyCount);
    for (int i = 0; i < armorCount; ++i) state(mover.armor[i].curArmor);
    for (int i = 0; i < bodyCount; ++i) state(mover.body[i].curInternalStructure);
}
class GameObjectManager;
// Hash authoritative live combat state without importing effect/runtime headers.
std::uint64_t combatSimulationHash(GameObjectManager& objects);
