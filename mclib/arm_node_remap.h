// Pure weapon-node remap for a mech whose arm has been shot off (no engine dependencies, unit-testable).
// A lost-arm weapon prefers a compatible surviving node, then any body node.
#pragma once

#include <span>

namespace mc2_arm_remap {

// Mirrors the MECH3D_WEAPONTYPE_* values of objectappearance.h.
inline constexpr long kAny = 0, kMissile = 1, kBallistic = 2, kNonEnergy = 3, kEnergy = 4, kDirect = 5;

struct Node {
	long weaponType;   // what the node accepts (kAny.. kDirect)
	bool onRightArm;
	bool onLeftArm;
	long used;         // how many weapons are assigned to it (stagger)
	float recycle = 0.0f; // seconds until this node can fire
};

inline bool nodeAccepts(long nodeType, long weaponType) {
	switch (weaponType) {
		case kMissile:   return nodeType == weaponType || nodeType == kAny || nodeType == kNonEnergy;
		case kBallistic: return nodeType == weaponType || nodeType == kAny || nodeType == kDirect || nodeType == kNonEnergy;
		case kEnergy:    return nodeType == weaponType || nodeType == kDirect || nodeType == kAny;
		default:         return true;
	}
}

// Prefer a ready node, then the shortest remaining recycle, then least used and
// lowest index. With zero recycle values this is the load-time least-used pick.
inline long roundRobinWeaponNode(std::span<const Node> nodes, long weaponType, bool rightArmOff, bool leftArmOff) {
	long best = -1;
	for (long i = 0; static_cast<size_t>(i) < nodes.size(); ++i) {
		if ((rightArmOff && nodes[i].onRightArm) || (leftArmOff && nodes[i].onLeftArm) || !nodeAccepts(nodes[i].weaponType, weaponType))
			continue;
		const float recycle = nodes[i].recycle > 0.0f ? nodes[i].recycle : 0.0f;
		const float bestRecycle = best >= 0 && nodes[best].recycle > 0.0f ? nodes[best].recycle : 0.0f;
		if (best < 0 || recycle < bestRecycle ||
			(recycle == bestRecycle && nodes[i].used < nodes[best].used)) {
			best = i;
		}
	}
	return best;
}

inline long remapLostArmNode(std::span<const Node> nodes, long own, long weaponType, bool rightArmOff, bool leftArmOff) {
	if (own < 0 || static_cast<size_t>(own) >= nodes.size())
		return own;
	if (!((rightArmOff && nodes[own].onRightArm) || (leftArmOff && nodes[own].onLeftArm)))
		return own;
	long best = roundRobinWeaponNode(nodes, weaponType, rightArmOff, leftArmOff);
	// A mod can have no compatible surviving hardpoint. Prefer any body node
	// over firing from a missing arm; exclude both arms in this fallback.
	if (best < 0)
		best = roundRobinWeaponNode(nodes, kAny, true, true);
	return best >= 0 ? best : own;
}

} // namespace mc2_arm_remap
