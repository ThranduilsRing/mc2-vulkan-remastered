// Trigger paths: code/vehicle_crush.h, code/gvehicl.cpp, code/mech_update.cpp.
// WHAT: the mech-versus-vehicle contact rule. A mech never passes through a ground vehicle: a vehicle of at most half the mech's tonnage that it steps on
// is crushed (destroyed, wreck left); a heavier one blocks the mech. Applies to every team and to AI mechs alike.
// WHY: owner 12-20 15:32 "yes crush light vehicles": a possessed mech walked through an LRM Carrier.
#pragma once

namespace mc2::collision {

enum class VehicleContact { Crush, Block };

inline VehicleContact vehicleContact(float mechTons, float vehicleTons) {
	return vehicleTons * 2.0f <= mechTons ? VehicleContact::Crush : VehicleContact::Block;
}

// Does a vehicle stop the mech walking into it? Only a heavier vehicle on the mech's own movement level (an airborne one passes over, as collsn.cpp).
inline bool vehicleBlocksMech(float mechTons, float vehicleTons, long mechLevel, long vehicleLevel) {
	return mechLevel == vehicleLevel && vehicleContact(mechTons, vehicleTons) == VehicleContact::Block;
}

// Do two ground circles (centres and extent radii in one unit) overlap?
inline bool circlesOverlap(float ax, float ay, float ar, float bx, float by, float br) {
	const float dx = ax - bx, dy = ay - by, r = ar + br;
	return dx * dx + dy * dy < r * r;
}

}  // namespace mc2::collision
