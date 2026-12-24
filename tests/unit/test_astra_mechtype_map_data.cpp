// tests/unit/test_astra_mechtype_map_data.cpp
//
// HIGH-1219 (Astra 12-19 mclib audit): mech node counts and node declarations [108][109], WalkClip/IdleClip commit-on-success
// [110]. Offline.
#include "doctest.h"
#include "mech_nodes.h"

#include <climits>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <optional>
#include <string_view>
#include <vector>

using namespace mc2;

namespace {
struct FakeIni {
	std::map<std::string, std::map<std::string, std::string>> blocks;
	std::string cur;
	bool seekBlock(std::string_view b) { cur = std::string(b); return blocks.count(cur) != 0; }
	bool readString(std::string_view id, char* buf, size_t cap) {
		const auto& blk = blocks[cur];
		const auto it = blk.find(std::string(id));
		if (it == blk.end()) return false;
		const size_t n = it->second.copy(buf, cap);
		buf[n] = '\0';
		return true;
	}
	std::optional<long> readLong(std::string_view id) {
		const auto& blk = blocks[cur];
		const auto it = blk.find(std::string(id));
		if (it == blk.end()) return std::nullopt;
		return std::stol(it->second);
	}
};
}  // namespace

TEST_CASE("mech 1219 item 108: node counts: negative or excessive or overflowing counts are rejected before any allocation") {
	CHECK_FALSE(mech_nodes::checkedTotal({1, -1, 1, 0}));   // sums to 1, weapon index offset negative
	CHECK_FALSE(mech_nodes::checkedTotal({LONG_MAX, 1, 0, 0}));
	CHECK_FALSE(mech_nodes::checkedTotal({0, 0, 0, mech_nodes::kMaxNodesPerKind + 1}));
	REQUIRE(mech_nodes::checkedTotal({2, 3, 1, 2}));
	CHECK(*mech_nodes::checkedTotal({2, 3, 1, 2}) == 8);
	REQUIRE(mech_nodes::checkedTotal({0, 0, 0, 0}));
	CHECK(*mech_nodes::checkedTotal({0, 0, 0, 0}) == 0);
	FakeIni ini;
	CHECK_FALSE(mech_nodes::readNodes(ini, {1, -1, 1, 0}, 0, 0));
}

TEST_CASE("mech 1219 item 109: node declarations: a missing block or name or WeaponType keeps the node slot; order is smoke then weapon then jump then foot") {
	FakeIni ini;
	ini.blocks["SmokeNode0"]["SmokeNodeName"] = "smk";
	ini.blocks["WeaponNode0"]["WeaponNodeName"] = "wpn";
	ini.blocks["WeaponNode0"]["WeaponType"] = "4";
	ini.blocks["JumpJetNode0"]["JumpNodeName"] = "jj";
	ini.blocks["FootNode0"]["FootNodeName"] = "ft";
	const auto parsed = mech_nodes::readNodes(ini, {1, 1, 1, 1}, -1, 0);
	REQUIRE(parsed);
	const auto& out = *parsed;
	REQUIRE(out.size() == 4);
	CHECK(out[0].name == "smk");
	CHECK(out[0].weaponType == -1);
	CHECK(out[1].name == "wpn");
	CHECK(out[1].weaponType == 4);
	CHECK(out[2].name == "jj");
	CHECK(out[3].name == "ft");

	FakeIni noType = ini;
	noType.blocks["WeaponNode0"].erase("WeaponType");
	const auto kept = mech_nodes::readNodes(noType, {1, 1, 1, 1}, -1, 0);
	REQUIRE(kept);
	REQUIRE(kept->size() == 4);
	CHECK((*kept)[1].name == "wpn");
	CHECK((*kept)[1].weaponType == 0);
	CHECK((*kept)[1].repaired);
	// a missing name or block keeps the slot (other nodes keep their indices); shipped fortress.ini has smoke nodes without blocks
	FakeIni noName = ini;
	noName.blocks["WeaponNode0"].erase("WeaponNodeName");
	const auto unnamed = mech_nodes::readNodes(noName, {1, 1, 1, 1}, -1, 0);
	REQUIRE(unnamed);
	CHECK((*unnamed)[1].name.empty());
	CHECK((*unnamed)[1].weaponType == 4);
	CHECK((*unnamed)[2].name == "jj");
	FakeIni fortress;
	for (int i = 0; i < 15; i++) {
		fortress.blocks["WeaponNode" + std::to_string(i)]["WeaponNodeName"] = "w" + std::to_string(i);
		fortress.blocks["WeaponNode" + std::to_string(i)]["WeaponType"] = "2";
	}
	const auto fort = mech_nodes::readNodes(fortress, {2, 15, 0, 0}, -1, 0);
	REQUIRE(fort);
	REQUIRE(fort->size() == 17);
	CHECK((*fort)[0].repaired);
	CHECK((*fort)[2].name == "w0");
	CHECK((*fort)[16].name == "w14");
	CHECK_FALSE((*fort)[16].repaired);
}

TEST_CASE("mech 1219 item 110: clip override: a failing override keeps a working stock clip; success commits the override") {
	std::vector<bool> calls;
	// override present but its load fails (invalid .ase header): stock is loaded, override is not committed
	auto r = mech_nodes::loadOverrideOrStock(true, [&](bool ov) { calls.push_back(ov); return ov ? -1 : 0; });
	CHECK_FALSE(r.overrideCommitted);
	CHECK(r.stockLoaded);
	CHECK(calls == std::vector<bool>{true, false});
	calls.clear();
	CHECK(mech_nodes::loadOverrideOrStock(true, [&](bool ov) { calls.push_back(ov); return 0; }).overrideCommitted);
	CHECK(calls == std::vector<bool>{true});
	calls.clear();
	r = mech_nodes::loadOverrideOrStock(false, [&](bool ov) { calls.push_back(ov); return 0; });
	CHECK_FALSE(r.overrideCommitted);
	CHECK(r.stockLoaded);
	CHECK(calls == std::vector<bool>{false});
}

