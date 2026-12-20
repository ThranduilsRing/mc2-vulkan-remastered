// Trigger: code/trigger_area.h (ABL trigger-area bounds and the TRIG save round trip; Astra HIGH #159 #160).
#include "doctest.h"
#include "trigger_area.h"

#include <algorithm>
#include <memory>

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
