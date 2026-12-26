#include "doctest.h"
#include "../../mclib/foot_effect_gate.h"

TEST_CASE("water foot rings: no ring for a unit that is only on sensors") {
    // Sensor-only enemy: legacy visible is true, sensorLevel is 2, meshDrawn(buildVisState()) is false.
    constexpr mc2::FootEffectGates hidden = mc2::footEffectGates(true, 2, false, false, true, true);
    CHECK_FALSE(hidden.dust);
    CHECK_FALSE(hidden.plant);
    CHECK_FALSE(hidden.any());
    // Own mech in water: home sensorLevel 5 and drawn mesh -> dust and rings.
    constexpr mc2::FootEffectGates own = mc2::footEffectGates(true, 5, true, false, true, true);
    CHECK(own.dust);
    CHECK(own.plant);
    // Visually acquired enemy in water: sensorLevel 0, drawn mesh -> rings only.
    constexpr mc2::FootEffectGates seen = mc2::footEffectGates(true, 0, true, false, true, true);
    CHECK_FALSE(seen.dust);
    CHECK(seen.plant);
    // Dry land, editor and stock effects off produce no plant ring.
    CHECK_FALSE(mc2::footEffectGates(true, 5, true, false, true, false).plant);
    CHECK_FALSE(mc2::footEffectGates(true, 5, true, true, true, true).plant);
    CHECK_FALSE(mc2::footEffectGates(true, 5, true, false, false, true).plant);
}
