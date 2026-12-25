#pragma once

namespace mc2 {
// Foot effects of a mech's geometry update. Stock dust and footprints need a home mech (sensorLevel > 4); water foot-plant
// rings only need a drawn mesh in water (mc2_vis::meshDrawn(buildVisState()), not the legacy visible flag: a unit that is
// only on sensors must not ring the water).
struct FootEffectGates {
    bool dust = false, plant = false;
    constexpr bool any() const { return dust || plant; }
};
constexpr FootEffectGates footEffectGates(bool visible, long sensorLevel, bool drawn, bool inEditor, bool useNonWeaponEffects, bool isWaking)
{
    const bool base = visible && !inEditor && useNonWeaponEffects;
    return {base && sensorLevel > 4, base && drawn && isWaking};
}
} // namespace mc2
