// Trigger: code/trigger_area.h (ABL trigger-area bounds and the TRIG save round trip; Astra HIGH #159 #160).
#include "doctest.h"
#include "trigger_area.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace {

// Out-of-range map writes land in the guard bytes on either side of the manager.
struct GuardedManager {
	unsigned char before[4096];
	TriggerAreaManager manager;
	unsigned char after[4096];
};

std::unique_ptr<GuardedManager> makeGuarded() {
	auto g = std::make_unique<GuardedManager>();
	std::fill(std::begin(g->before), std::end(g->before), static_cast<unsigned char>(0xA5));
	std::fill(std::begin(g->after), std::end(g->after), static_cast<unsigned char>(0xA5));
	return g;
}

bool guardsIntact(const GuardedManager& g) {
	return std::all_of(std::begin(g.before), std::end(g.before), [](unsigned char b) { return b == 0xA5; }) &&
	       std::all_of(std::begin(g.after), std::end(g.after), [](unsigned char b) { return b == 0xA5; });
}

constexpr long kTeam = std::to_underlying(TRIGGER_AREA_TEAM);

// A TRIG v1 payload written field by field, for entries saveSection never writes.
struct RawEntry { std::uint8_t handle; std::int8_t type; std::int32_t param; std::array<std::int32_t, 4> dim; bool hit; };
mc2::save::Bytes rawSection(std::initializer_list<RawEntry> entries) {
	mc2::save::Archive a;
	auto count = static_cast<std::uint32_t>(entries.size());
	a(count);
	for (RawEntry e : entries)
		a(e.handle, e.type, e.param, e.dim, e.hit);
	REQUIRE(a.good());
	return a.bytes();
}

std::string readRepoFile(const char* relPath) {
	std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + relPath, std::ios::binary);
	REQUIRE_MESSAGE(in.good(), "cannot open " << relPath);
	std::ostringstream text;
	text << in.rdbuf();
	return text.str();
}

}  // namespace

TEST_CASE("trigger area: add and remove with coordinates outside the map stay inside the manager (#159)") {
	auto g = makeGuarded();
	TriggerAreaManager& m = g->manager;
	const long low = m.add(-3, 0, 3, 3, kTeam, 0);      // the audit's call: row tile -1
	CHECK(low == 1);
	CHECK(guardsIntact(*g));
	const long high = m.add(3060, 3060, 3075, 3075, kTeam, 0);   // row and column tiles past 1023
	CHECK(high == 2);
	CHECK(guardsIntact(*g));
	const long far = m.add(-30000, -30000, 30000, 30000, kTeam, 0);
	CHECK(far == 3);
	CHECK(guardsIntact(*g));
	m.remove(low);
	m.remove(high);
	m.remove(far);
	CHECK(guardsIntact(*g));
	// In-map rectangles keep their legacy tiles.
	const long inMap = m.add(30, 30, 60, 60, kTeam, 0);
	CHECK(m.map[10][11] == inMap);
	CHECK(m.map[19][20] == inMap);
	CHECK(m.map[20][20] == 0);
}

TEST_CASE("trigger area: definitions and latched hits survive save and load (#160)") {
	auto saved = std::make_unique<TriggerAreaManager>();
	const long a = saved->add(30, 30, 60, 60, kTeam, 2);
	const long b = saved->add(90, 120, 150, 180, std::to_underlying(TRIGGER_AREA_MOVER), 0);
	REQUIRE(a == 1);
	REQUIRE(b == 2);
	saved->triggerAreas[a].hit = true;   // setHit latched it before the save
	const auto bytes = saved->saveSection();
	REQUIRE_FALSE(bytes.empty());

	auto loaded = std::make_unique<TriggerAreaManager>();   // the load path builds a fresh manager
	REQUIRE(loaded->restoreSection(bytes, 1));
	CHECK(loaded->isHit(a));
	CHECK_FALSE(loaded->isHit(b));
	for (long h : {a, b}) {
		CHECK(loaded->triggerAreas[h].type == saved->triggerAreas[h].type);
		CHECK(loaded->triggerAreas[h].param == saved->triggerAreas[h].param);
		for (int d = 0; d < 4; ++d) CHECK(loaded->triggerAreas[h].dim[d] == saved->triggerAreas[h].dim[d]);
	}
	CHECK(loaded->map[10][11] == a);
	CHECK(loaded->map[30][41] == b);
	CHECK(loaded->add(0, 0, 3, 3, kTeam, 0) == 3);   // restored slots stay taken
	loaded->reset(a);
	CHECK_FALSE(loaded->isHit(a));
}

TEST_CASE("trigger area: no areas saves nothing; a bad payload leaves the manager untouched") {
	auto empty = std::make_unique<TriggerAreaManager>();
	CHECK(empty->saveSection().empty());   // absent TRIG section = the fresh manager every legacy load built

	auto saved = std::make_unique<TriggerAreaManager>();
	saved->add(30, 30, 60, 60, kTeam, 2);
	auto bytes = saved->saveSection();
	REQUIRE_FALSE(bytes.empty());

	auto target = std::make_unique<TriggerAreaManager>();
	const long kept = target->add(3, 3, 9, 9, kTeam, 4);
	CHECK_FALSE(target->restoreSection(bytes, 2));   // a newer version than this build reads
	auto truncated = bytes;
	truncated.pop_back();
	CHECK_FALSE(target->restoreSection(truncated, 1));
	auto badHandle = bytes;
	badHandle[4] = 0;   // first entry's handle: slot 0 is never handed out
	CHECK_FALSE(target->restoreSection(badHandle, 1));
	CHECK(target->triggerAreas[kept].param == 4);
	CHECK(target->map[1][2] == kept);
}

TEST_CASE("trigger area: 15 areas of every type, overlap, a hit and a removal come back the same (#160)") {
	auto saved = std::make_unique<TriggerAreaManager>();
	for (long i = 1; i < MAX_TRIGGER_AREAS; i++) {
		const long type = i == 15 ? 7 : 1 + (i - 1) % 4;   // 7: a mod type the game ignores is kept, not refused
		const long row = 30 * i;
		REQUIRE(saved->add(row, 30, row + 30, 60 + 3 * i, type, i * 11) == i);
	}
	REQUIRE(saved->add(0, 0, 3, 3, kTeam, 0) == 0);   // full
	saved->remove(9);
	REQUIRE(saved->add(150, 45, 180, 90, kTeam, 3) == 9);   // overlaps area 5, added last so its tiles win
	saved->triggerAreas[12].hit = true;
	saved->remove(4);
	const auto bytes = saved->saveSection();
	REQUIRE_FALSE(bytes.empty());

	auto loaded = std::make_unique<TriggerAreaManager>();
	REQUIRE(loaded->restoreSection(bytes, TriggerAreaManager::kSectionVersion));
	for (long h = 1; h < MAX_TRIGGER_AREAS; h++) {
		INFO("area " << h);
		CHECK(loaded->triggerAreas[h].type == saved->triggerAreas[h].type);
		if (saved->triggerAreas[h].type == std::to_underlying(TRIGGER_AREA_NONE))
			continue;
		CHECK(loaded->triggerAreas[h].param == saved->triggerAreas[h].param);
		for (int d = 0; d < 4; ++d) CHECK(loaded->triggerAreas[h].dim[d] == saved->triggerAreas[h].dim[d]);
		CHECK(loaded->isHit(h) == saved->isHit(h));
	}
	CHECK(loaded->isHit(12));
	CHECK_FALSE(loaded->isHit(4));
	CHECK(std::memcmp(loaded->map, saved->map, sizeof(saved->map)) == 0);
	CHECK(loaded->add(0, 0, 3, 3, kTeam, 0) == 4);   // the removed place is the first free one again
}

TEST_CASE("trigger area: the removed place stays free, a later hit stays latched, the payload is small") {
	auto saved = std::make_unique<TriggerAreaManager>();
	REQUIRE(saved->add(30, 30, 60, 60, kTeam, 0) == 1);
	REQUIRE(saved->add(90, 90, 120, 120, kTeam, 0) == 2);
	REQUIRE(saved->add(150, 150, 180, 180, kTeam, 0) == 3);
	saved->triggerAreas[3].hit = true;
	saved->remove(1);
	const auto bytes = saved->saveSection();
	CHECK(bytes.size() < 1024);

	auto loaded = std::make_unique<TriggerAreaManager>();
	REQUIRE(loaded->restoreSection(bytes, 1));
	CHECK(loaded->isHit(3));
	CHECK_FALSE(loaded->isHit(1));
	CHECK_FALSE(loaded->isHit(2));
	CHECK(loaded->triggerAreas[2].type == kTeam);
	CHECK(loaded->add(0, 0, 3, 3, kTeam, 0) == 1);
}

TEST_CASE("trigger area: an area over the map edge is kept with the others") {
	auto saved = std::make_unique<TriggerAreaManager>();
	const long edge = saved->add(30, -10, 60, 20, kTeam, 0);   // a mod script reaching over the west edge
	const long normal = saved->add(90, 90, 120, 120, kTeam, 0);
	saved->triggerAreas[edge].hit = true;
	saved->triggerAreas[normal].hit = true;
	auto loaded = std::make_unique<TriggerAreaManager>();
	REQUIRE(loaded->restoreSection(saved->saveSection(), 1));
	CHECK(loaded->isHit(edge));
	CHECK(loaded->isHit(normal));
	CHECK(loaded->triggerAreas[edge].dim[1] == -10);
}

TEST_CASE("trigger area: a place outside 1..15, a place used twice or type 0 refuses the section") {
	const std::array<std::int32_t, 4> dim{30, 30, 60, 60};
	auto check = [](const mc2::save::Bytes& bytes) {
		auto target = std::make_unique<TriggerAreaManager>();
		const long kept = target->add(3, 3, 9, 9, kTeam, 4);
		CHECK_FALSE(target->restoreSection(bytes, 1));
		CHECK(target->triggerAreas[kept].param == 4);
		CHECK(target->triggerAreas[2].type == std::to_underlying(TRIGGER_AREA_NONE));
	};
	check(rawSection({{0, 2, 0, dim, false}}));
	check(rawSection({{16, 2, 0, dim, false}}));
	check(rawSection({{2, 2, 0, dim, false}, {2, 2, 0, dim, false}}));
	check(rawSection({{2, 0, 0, dim, false}}));
	auto target = std::make_unique<TriggerAreaManager>();
	CHECK(target->restoreSection(rawSection({{2, 2, 0, dim, true}, {5, 9, 0, dim, false}}), 1));
	CHECK(target->isHit(2));
	CHECK(target->add(0, 0, 3, 3, kTeam, 0) == 1);
}

TEST_CASE("trigger area: the mission save writes TRIG and the load reads it beside the stances") {
	const std::string save = readRepoFile("code/saveload.cpp");
	const std::string load = readRepoFile("code/saveload_load.cpp");
	const auto saveSystems = save.find("mc2::systems::writeBlocks(");
	const auto saveTrig = save.find("sections.add(mc2::save::tagTriggerAreas");
	REQUIRE(saveSystems != std::string::npos);
	REQUIRE(saveTrig != std::string::npos);
	CHECK(saveSystems < saveTrig);
	CHECK(save.find("triggerAreaMgr->saveSection()") != std::string::npos);
	const auto loadSystems = load.find("mc2::systems::readBlocks(");
	const auto loadTrig = load.find("sections.find(mc2::save::tagTriggerAreas)");
	REQUIRE(loadSystems != std::string::npos);
	REQUIRE(loadTrig != std::string::npos);
	CHECK(loadTrig > loadSystems);
	CHECK(load.find("triggerAreaMgr->restoreSection(", loadTrig) != std::string::npos);
}

TEST_CASE("trigger area: the script's yes is logged once per hit, again after a reset or a load") {
	auto m = std::make_unique<TriggerAreaManager>();
	const long area = m->add(30, 30, 60, 60, kTeam, 0);
	CHECK_FALSE(m->firstHitAnswer(area));   // not hit: no yes to log
	m->triggerAreas[area].hit = true;
	CHECK(m->firstHitAnswer(area));
	CHECK_FALSE(m->firstHitAnswer(area));   // the script asks every pass
	CHECK(m->isHit(area));
	m->reset(area);
	m->triggerAreas[area].hit = true;
	CHECK(m->firstHitAnswer(area));
	auto loaded = std::make_unique<TriggerAreaManager>();
	REQUIRE(loaded->restoreSection(m->saveSection(), 1));
	CHECK(loaded->firstHitAnswer(area));
	CHECK_FALSE(loaded->firstHitAnswer(0));
	CHECK_FALSE(loaded->firstHitAnswer(MAX_TRIGGER_AREAS));
}
