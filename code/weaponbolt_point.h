#pragma once
// The point a bolt flies to, and the rules that keep a missing target or point from being read as an address.
// Pure: no game objects, so the rows in tests/unit/test_weaponbolt.cpp run on plain values.
#include "math/glm_config.h"
#include <glm/glm.hpp>

namespace mc2::bolt_point {

// The stored point when there is one, else the fallback (the bolt's own position).
inline glm::vec3 storedOr(const glm::vec3* stored, const glm::vec3& fallback) { return stored ? *stored : fallback; }

// A mech's hit node is read from its appearance; a mech without one (an imported body not converted) is aimed by hotspot.
inline bool useHitNode(bool isMech, bool hasAppearance) { return isMech && hasAppearance; }

// A saved bolt with x == y == z is read back as "no point", except a live sight shot, which keeps its endpoint.
inline bool loadsAsAbsent(bool sightPoint, bool exists, const glm::vec3& p)
{
	return (!sightPoint || !exists) && p.x == p.y && p.x == p.z;
}

}
