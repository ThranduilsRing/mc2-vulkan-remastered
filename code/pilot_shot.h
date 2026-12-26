#pragma once

namespace mc2::pilot {
// Bolt saves and state hashes already carry both the signed hotspot and target
// position. Reserve a distinct value from vehicle (-1) and mech (0, 1) nodes.
inline constexpr int kSightPoint = -2;

// The stock XY arrival test sees a vertical shot as already there on launch.
constexpr float remainingSquared(int hotspot, float x, float y, float z) {
	return x*x + y*y + (hotspot == kSightPoint ? z*z : 0.0f);
}
}
