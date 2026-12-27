#pragma once
#include "math/glm_config.h"
#include <vector>

class Appearance;
class GameObject;

namespace mc2::pilot {
float wreckDrop(GameObject* vehicle);  // presentation translation in world units

// Main publishes these with the camera before the bounds pass. The map anchor
// of an air mover can be far outside the frustum below the aircraft.
struct FlightBounds {
	const Appearance* appearance;
	glm::vec3 centre;

	void centreBox(glm::vec3 (&corners)[8]) const {
		const auto offset = centre - (corners[0] + corners[4]) * 0.5f;
		for (auto& corner : corners) corner += offset;
	}
};
inline std::vector<FlightBounds> flightBounds;
inline const FlightBounds* flightFor(const Appearance* appearance) {
	for (const auto& flight : flightBounds)
		if (flight.appearance == appearance) return &flight;
	return nullptr;
}
}
