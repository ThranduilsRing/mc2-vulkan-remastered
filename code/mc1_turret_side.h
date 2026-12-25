#pragma once

// MC1 structure scripts call objectChangeSides on their turrets on every pass (objectSide reads a part id, never the alignment),
// and Turret::setTeamId clears the turret's target and re-arms its flash; only a real side change may set the team.
template <typename Object>
inline void changeMc1TurretSide(Object& object, long newSide)
{
	if (object.getTeamId() != newSide)
		object.setTeamId(newSide, false);
}
