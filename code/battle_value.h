#pragma once

#include <istream>
#include <optional>
#include <vector>

// Informational MC2 rating only; no dependency on simulation or logistics state.
namespace mc2bv {
struct Profile {
    int version{};
    double armor{}, structure{}, defensiveEquipment{};
    double defenseSpeed{}, jump{}, offenseSpeed{};
    double unsustained{}, ammoPerShot{}, ammoCap{};
    double vehiclePerRating{}; // vehicle profile: BV per authored BattleRating, for units without a component list
    // Profile v2 (DPS-weighted). Unused by v1.
    double weaponScale{100}, rangeRef{60}; // weapon BV = scale * damage / recycle * sqrt(maxRange / rangeRef)
    double excess{0.5};                    // share of a weapon's value kept when its heat does not fit the sink budget
    double ecm{0.1}, sensorCap{800}, sensorDivisor{16000};
    double rangeShort{60}, rangeMedium{120}, rangeLong{180}; // meters: the longest reach of each weapon band (gamesys.fit)
};

// Reject missing, duplicate, unknown, nonfinite or unsupported profile values.
std::optional<Profile> readProfile(std::istream& input);

struct Layout {
    double armor{}, structure{};
    // TODO(chassis-layout-model): per-location/rear armor terms in profile v2.
};
struct Variant {
    double speed{}, jump{}, heatBudget{}; // lab speed class and sink capacity
};
struct Weapon {
    double rating{}, heat{}; // compbas BR and lab heat columns
    // nullopt = energy weapon; otherwise allocated shots, zero = unusable.
    std::optional<double> ammoShots;
};
struct Components {
    std::vector<Weapon> weapons;
    double defensiveEquipment{}; // v1 only
    double ecm{}, sensor{};      // v2: strongest ECM and sensor range on the chassis
};

// Profile v2 weapon BV: damage per volley over recycle, weighted by reach. Missile racks pass the missiles that
// land per volley as `volley` (a damage multiplier).
double weaponRating(double damage, double volley, double recycle, double maxRange, const Profile&);

// Inputs must be finite and nonnegative; invalid input throws invalid_argument.
// Profile v3 is canon tabletop BV2 (see computeCanon in battle_value.cpp): same inputs, tabletop meaning.
// Profile v2 keeps half the value of weapons whose lab heat exceeds the sink budget (the lab rule) and has no ammo term.
// Profile v1 allocates the sustainable heat budget by BR/heat efficiency.
// Adding a weapon cannot reduce the value of weapons already installed.
int compute(const Layout&, const Variant&, const Components&, const Profile&);
// Vehicle profile: turrets, infantry and trucks carry only an authored BattleRating; this puts it on the mech BV scale.
int vehicleValue(double battleRating, const Profile&);
} // namespace mc2bv
