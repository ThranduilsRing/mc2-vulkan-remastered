// mclib/mech_nodes.h
//
// HIGH-1219 [108][109][110]: load-time checks for a mech .ini's smoke/weapon/jumpjet/foot node tables and for the
// WalkClip/IdleClip override. Header-only and free of engine types so unit tests reach the production decisions.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::mech_nodes {

inline constexpr long kMaxNodesPerKind = 256;

struct Counts {
	long smoke = 0;
	long weapon = 0;
	long jump = 0;
	long foot = 0;
};

// Rejects a negative or excessive count of any kind; the total is then at most 4 * kMaxNodesPerKind (no overflow).
inline std::optional<long> checkedTotal(const Counts& c) {
	for (const long n : {c.smoke, c.weapon, c.jump, c.foot})
		if (n < 0 || n > kMaxNodesPerKind)
			return std::nullopt;
	return c.smoke + c.weapon + c.jump + c.foot;
}

struct Node {
	std::string name;
	long weaponType = 0;
	bool repaired = false;	// block, name or WeaponType was missing: the slot is kept (empty name / `anyType`) so the other nodes keep their indices
};

// Reader concept (mechFile adapter in mech3d_type.cpp): bool seekBlock(const char*), bool readString(id, char* buf, size_t cap),
// std::optional<long> readLong(id); the bools are true on success. Returns the nodes in table order (smoke, weapon, jump, foot),
// or nullopt for a bad count. A declared node with a missing block, name or WeaponType keeps its slot, flagged repaired: main loaded
// such files (shipped centurion.ini has 6 weapon nodes and 5 types, fortress.ini has smoke nodes without blocks).
template <class Reader>
std::optional<std::vector<Node>> readNodes(Reader& r, const Counts& c, long noneType, long anyType) {
	std::vector<Node> out;
	if (!checkedTotal(c))
		return std::nullopt;
	auto one = [&](const char* prefix, const char* nameId, long i, bool weapon) {
		const std::string block = std::string(prefix) + std::to_string(i);
		char name[512] = {};
		Node n;
		n.weaponType = weapon ? anyType : noneType;
		if (!r.seekBlock(block)) {
			n.repaired = true;
		} else {
			if (!r.readString(nameId, name, sizeof(name) - 1) || name[0] == '\0') {
				name[0] = '\0';
				n.repaired = true;
			}
			if (weapon) {
				const std::optional<long> type = r.readLong("WeaponType");
				if (type)
					n.weaponType = *type;
				else
					n.repaired = true;
			}
		}
		n.name = name;
		out.push_back(std::move(n));
	};
	for (long i = 0; i < c.smoke; ++i) one("SmokeNode", "SmokeNodeName", i, false);
	for (long i = 0; i < c.weapon; ++i) one("WeaponNode", "WeaponNodeName", i, true);
	for (long i = 0; i < c.jump; ++i) one("JumpJetNode", "JumpNodeName", i, false);
	for (long i = 0; i < c.foot; ++i) one("FootNode", "FootNodeName", i, false);
	return out;
}

// Which path a gesture animation loads from. The override is tried first into a temporary; `load(path)` returns 0 on success.
// overrideCommitted: the override loaded (commit it); otherwise the stock path was used (override failed or absent) and
// `load` is called with the stock path again after an override failure so the caller ends with a working clip.
struct ClipLoad {
	bool overrideCommitted = false;
	bool stockLoaded = false;
};
template <class Load>
ClipLoad loadOverrideOrStock(bool haveOverride, Load&& load) {
	if (haveOverride && load(true) == 0)
		return {true, false};
	return {false, load(false) == 0};
}

}  // namespace mc2::mech_nodes
