#pragma once

namespace mc2::pilot {
// Bolt saves and state hashes already carry both the signed hotspot and target
// position. Reserve a distinct value from vehicle (-1) and mech (0, 1) nodes.
inline constexpr int kSightPoint = -2;

// The stock XY arrival test sees a vertical shot as already there on launch.
constexpr float remainingSquared(int hotspot, float x, float y, float z) {
	return x*x + y*y + (hotspot == kSightPoint ? z*z : 0.0f);
}

// The change in squared range can exceed the remaining squared range even
// two travel steps away. An aimed shot has a known stationary endpoint.
constexpr bool reachedSightPoint(float remaining2, float step, bool arcing) {
	return !arcing && remaining2 <= step * step;
}
}
