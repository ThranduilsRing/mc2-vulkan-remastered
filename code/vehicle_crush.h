// Trigger paths: code/vehicle_crush.h, code/gvehicl.cpp, code/mech_update.cpp.
// WHAT: the mech-versus-vehicle contact rule. A mech never passes through a ground vehicle: a vehicle of at most half the mech's tonnage it
// touches is crushed (destroyed, wreck left); a heavier one blocks the mech. Applies to every team and to AI mechs alike.
// WHY: owner 12-20 15:32 "yes crush light vehicles": a possessed mech walked through an LRM Carrier.
// ONE contact rule for crush and block (BattleMech::update asks mechStepVsVehicle once per vehicle per step): the piloted mech touches a vehicle
// when its step closes inside the radius sum; an AI mech (the path planner closes the vehicle's own cell and lets it pass the cells around it, so
// it legally passes trucks at 30 wu) touches only a vehicle whose own cell the step enters.
#pragma once

namespace mc2::collision {

enum class VehicleContact { Crush, Block };

inline VehicleContact vehicleContact(float mechTons, float vehicleTons) {
	return vehicleTons * 2.0f <= mechTons ? VehicleContact::Crush : VehicleContact::Block;
}

// Movement level 2 is airborne (collsn.cpp detectCollision): the pair is skipped when exactly one of them flies. A hovercraft (level 1) and a
// ground mech (level 0) do touch.
inline bool movementLevelsMeet(long mechLevel, long vehicleLevel) {
	return (mechLevel == 2) == (vehicleLevel == 2);
}

// Does a vehicle stop the mech walking into it? Only a heavier vehicle the mech can touch (see movementLevelsMeet).
inline bool vehicleBlocksMech(float mechTons, float vehicleTons, long mechLevel, long vehicleLevel) {
	return movementLevelsMeet(mechLevel, vehicleLevel) && vehicleContact(mechTons, vehicleTons) == VehicleContact::Block;
}

// Do two ground circles (centres and extent radii in one unit) overlap?
inline bool circlesOverlap(float ax, float ay, float ar, float bx, float by, float br) {
	const float dx = ax - bx, dy = ay - by, r = ar + br;
	return dx * dx + dy * dy < r * r;
}

// A mech whose type is an empty stand-in has extent 0 (the Turkina stopped 20 wu from a vehicle's centre, not 32): never count less than a small mech's.
inline float mechContactExtent(float extent) {
	return extent < 12.0f ? 12.0f : extent;
}

enum class StepResult { Pass, Crush, Block };

struct VehicleFacts {
	bool friendly = false;   // of the mech's own side or an allied one: only a mech the player pilots touches it
	bool exists = true, tangible = true, destroyed = false, disabled = false;   // a wreck, a disabled hulk and a withdrawn vehicle are not in the way
	float tons = 0.0f, extent = 0.0f;
	long level = 0;
	float x = 0.0f, y = 0.0f;
};

struct MechStep {
	float tons = 0.0f, extent = 0.0f;
	long level = 0;
	bool piloted = false;
	float fromX = 0.0f, fromY = 0.0f, toX = 0.0f, toY = 0.0f;
	bool toVehicleCell = false;   // the step ends in the vehicle's own map cell
};

inline StepResult mechStepVsVehicle(const MechStep& m, const VehicleFacts& v) {
	if (!v.exists || !v.tangible || v.destroyed)
		return StepResult::Pass;
	if (v.friendly && !m.piloted)   // as in 0.1.4: an ordered lance passes its own side's vehicles, no stop and no damage
		return StepResult::Pass;
	if (!m.piloted && v.disabled)   // the path planner skips disabled movers, so an AI mech's path runs through them
		return StepResult::Pass;
	if (!movementLevelsMeet(m.level, v.level))
		return StepResult::Pass;
	const float r = v.extent + m.extent;
	const float nd = (m.toX - v.x) * (m.toX - v.x) + (m.toY - v.y) * (m.toY - v.y);
	const float cd = (m.fromX - v.x) * (m.fromX - v.x) + (m.fromY - v.y) * (m.fromY - v.y);
	if (!(nd < r * r && nd < cd))   // inside the radius sum and closing: moving apart stays free
		return StepResult::Pass;
	if (!m.piloted && !m.toVehicleCell)
		return StepResult::Pass;
	return vehicleContact(m.tons, v.tons) == VehicleContact::Crush ? StepResult::Crush : StepResult::Block;
}

}  // namespace mc2::collision
