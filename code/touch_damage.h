#pragma once

namespace mc2::terrobj {

// A touch hands the object's whole damage level over as one shot, and a shot
// cannot hold more than maxShotDamage; objects above it cannot be destroyed that way.
constexpr bool touchDestroys(float damageLevel, float maxShotDamage) {
	return damageLevel >= 0.0f && damageLevel <= maxShotDamage;
}

}
