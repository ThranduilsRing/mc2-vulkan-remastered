#include "doctest.h"
#include "mover_los_epoch.h"
#include <vector>
#include "goal_area_memo.h"
#include <random>
#include "sensor_los_cache.h"
#include "move_solvectx.h"
#include "move_blocker_rules.h"

namespace {
// The scan of mover_path.cpp's goal window: one reachability search per distinct destination area.
unsigned goalScan(const std::vector<long>& grid, long curArea, bool (*reachable)(long)) {
	mc2::GoalAreaMemo memo(curArea, 70);
	unsigned searches = 0;
	for (long area : grid) {
		if (area == curArea || area == -1) continue;
		if (memo.get(area) == 0) {
			++searches;
			memo.set(curArea, area, reachable(area) ? 1 : 2);
		}
	}
	return searches;
}
}

TEST_CASE("goal area memo searches once per destination area and keeps no state between calculations")
{
	std::mt19937 random(0x53494d);
	std::vector<long> grid;
	for (int cell = 0; cell < 61 * 61; ++cell) grid.push_back(random() % 10);
	// Negative answers are cached too (no backing table at all).
	CHECK(goalScan(grid, 0, [](long) { return false; }) == 9);
	CHECK(goalScan(grid, 0, [](long a) { return a % 2 == 0; }) == 9);
	// A second calculation (other team, captured gate) starts empty and is not answered from the first.
	mc2::GoalAreaMemo first(0, 70);
	first.set(0, 5, 2);
	CHECK(first.get(5) == 2);
	mc2::GoalAreaMemo second(0, 70);
	CHECK(second.get(5) == 0);
	// Pairs from another source area and out-of-range areas are ignored.
	first.set(3, 6, 1);
	first.set(0, 70, 1);
	CHECK(first.get(6) == 0);
	CHECK(first.get(70) == 0);
	CHECK(first.get(-1) == 0);
}

TEST_CASE("sensor LOS epoch differential handle reuse")
{
	struct Object { int position = 0; } objects[4];
	mc2::SensorLosCache<Object*, int, std::uint8_t> cache;
	std::vector<std::pair<Object*, int>> plain;
	std::mt19937 random(0x4c4f53);
	int plainLoads = 0, epochLoads = 0;
	for (int scan = 0; scan < 600; ++scan) {
		const auto count = random() % 16;
		plain.assign(count, {});
		cache.beginScan(count);
		for (int call = 0; call < 100; ++call) {
			auto* object = &objects[random() % 4];
			object->position = static_cast<int>(random());
			const auto handle = random() % 18;
			const bool eligible = random() % 4 != 0; // outside scan / non-mover bypass
			int expected;
			if (!eligible || handle >= plain.size()) { ++plainLoads; expected = object->position; }
			else {
				auto& [identity, position] = plain[handle];
				if (identity != object) { ++plainLoads; position = object->position; identity = object; }
				expected = position;
			}
			CHECK(cache.get(handle, object, eligible, [&] { ++epochLoads; return object->position; }) == expected);
			CHECK(epochLoads == plainLoads);
		}
	}
}

TEST_CASE("sensor LOS epoch wrap invalidates untouched identity")
{
	int object = 7;
	mc2::SensorLosCache<int*, int, std::uint8_t> cache;
	CHECK(cache.get(0, &object, false, [&] { return object; }) == 7);
	cache.beginScan(2);
	CHECK(cache.get(0, &object, true, [&] { return object; }) == 7);
	object = 9;
	for (int scan = 0; scan < 255; ++scan) cache.beginScan(2);
	CHECK(cache.get(0, &object, true, [&] { return object; }) == 9);
}

TEST_CASE("mover LOS epoch table")
{
	std::vector<uint16_t> cells(16, 0);
	uint16_t epoch = 0;
	mc2::losEpochAdvance(cells, epoch);
	CHECK(epoch == 1);
	CHECK(mc2::losEpochState(cells[3], epoch) == 0);
	cells[3] = mc2::losEpochCell(epoch, true);
	cells[4] = mc2::losEpochCell(epoch, false);
	CHECK(mc2::losEpochState(cells[3], epoch) == 2);
	CHECK(mc2::losEpochState(cells[4], epoch) == 1);
	mc2::losEpochAdvance(cells, epoch);
	CHECK(mc2::losEpochState(cells[3], epoch) == 0);
	CHECK(mc2::losEpochState(cells[4], epoch) == 0);
	// wrap: a stale cell must never alias the new epoch
	cells[5] = mc2::losEpochCell(epoch, true);
	epoch = mc2::kLosEpochLimit - 1;
	mc2::losEpochAdvance(cells, epoch);
	CHECK(epoch == 1);
	CHECK(mc2::losEpochState(cells[5], epoch) == 0);
}

TEST_CASE("jump offsets beyond the rated horizontal range are rejected")
{
	mc2_move::SolverScratch scratch;
	CHECK(scratch.jumpOffsetInRange(15, 15)); // unlimited until a range is set
	const float cell = 128.0f / 3.0f; // five jets rate 640 world units
	scratch.jumpRangeCellsSq = (640.0f / cell) * (640.0f / cell);
	CHECK_FALSE(scratch.jumpOffsetInRange(15, 15));
	CHECK(scratch.jumpOffsetInRange(15, 0));
	CHECK_FALSE(scratch.jumpOffsetInRange(12, 12));
	scratch.jumpRangeCellsSq = (768.0f / cell) * (768.0f / cell); // Long Jump adds a jet
	CHECK(scratch.jumpOffsetInRange(12, 12));
	CHECK_FALSE(scratch.jumpOffsetInRange(19, 0));
}

TEST_CASE("last-step traffic yields only for a bare path lock; layers and jumpers do not block")
{
	// finalStepRethinksPath(locked, blocked, clip, gate, lockEnd, blockEnd): both end flags are true for any short path.
	CHECK_FALSE(mc2::finalStepRethinksPath(true, false, false, false, true, true));  // unit crossing the last cell
	CHECK(mc2::finalStepRethinksPath(true, true, false, false, true, true));         // impassable cell too
	CHECK(mc2::finalStepRethinksPath(true, false, false, true, true, true));         // closed gate
	CHECK(mc2::finalStepRethinksPath(false, false, true, false, false, true));       // corner clip at the end
	CHECK_FALSE(mc2::finalStepRethinksPath(true, false, false, false, false, false)); // not near the end
	// moverBlocksLayer(moverIsAir, moverIsJumping, mapIsAir)
	CHECK(mc2::moverBlocksLayer(false, false, false));  // grounded blocker on a ground map
	CHECK_FALSE(mc2::moverBlocksLayer(true, false, false)); // helicopter overhead
	CHECK_FALSE(mc2::moverBlocksLayer(false, true, false)); // jumping mech
	CHECK(mc2::moverBlocksLayer(true, false, true));    // air blocker on an air map
}
