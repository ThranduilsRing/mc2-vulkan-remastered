// Trigger paths: code/static_footprint.h, code/carnage.cpp, code/collsn.cpp, code/rubble_cells.h, code/bldng.cpp.
#include "static_footprint.h"
#include "rubble_cells.h"
#include "doctest.h"
#include <cmath>
#include <vector>

using namespace mc2::collision;

namespace {
// Synthetic stock fence: 0.36 x 43.3 wu, pivot at one end, rotated by yaw (radians) about the pivot at (px,py).
std::vector<float> fencePoints(float px, float py, float yaw) {
	std::vector<float> xy;
	const float c = std::cos(yaw), s = std::sin(yaw);
	for (float z : {0.0f, 10.8f, 21.6f, 32.4f, 43.3f})
		for (float x : {-0.18f, 0.18f}) {
			xy.push_back(px + x * c - z * s);
			xy.push_back(py + x * s + z * c);
		}
	return xy;
}
}

TEST_CASE("footprintFromPoints: fence becomes a segment at any yaw") {
	for (float yawDeg : {0.0f, 90.0f, 45.0f, -30.0f}) {
		const float yaw = yawDeg * 3.14159265f / 180.0f;
		const auto xy = fencePoints(100.0f, -50.0f, yaw);
		const Footprint2 f = footprintFromPoints(xy, 100.0f, -50.0f, 20.0f);
		REQUIRE(f.segment);
		const float ex = 100.0f - 43.3f * std::sin(yaw), ey = -50.0f + 43.3f * std::cos(yaw);
		const float dPivotA = std::hypot(f.ax - 100.0f, f.ay + 50.0f), dPivotB = std::hypot(f.bx - 100.0f, f.by + 50.0f);
		const float nearEnd = dPivotA < dPivotB ? dPivotA : dPivotB;
		CHECK(nearEnd < 0.5f);
		const float fx = dPivotA < dPivotB ? f.bx : f.ax, fy = dPivotA < dPivotB ? f.by : f.ay;
		CHECK(std::hypot(fx - ex, fy - ey) < 0.5f);
		CHECK(f.halfWidth < 0.5f);
	}
}

TEST_CASE("footprintFromPoints: a square hut stays the authored circle") {
	const float xy[] = {-30, -30, 30, -30, 30, 30, -30, 30};
	const Footprint2 f = footprintFromPoints(xy, 5.0f, 6.0f, 40.0f);
	CHECK_FALSE(f.segment);
	CHECK(f.extent == 40.0f);
	CHECK(f.pivotX == 5.0f);
}

TEST_CASE("moverTouches: far end of a fence hits, beside the middle does not") {
	const auto xy = fencePoints(0.0f, 0.0f, 0.0f);
	const Footprint2 f = footprintFromPoints(xy, 0.0f, 0.0f, 20.0f);
	REQUIRE(f.segment);
	CHECK(moverTouches(f, 0.0f, 40.0f, 5.0f));       // far end: the legacy pivot circle missed this
	CHECK(moverTouches(f, 3.0f, 21.0f, 5.0f));       // middle, crossing
	CHECK_FALSE(moverTouches(f, 20.0f, 21.0f, 5.0f)); // 20 wu beside the middle
	CHECK_FALSE(moverTouches(f, 0.0f, 60.0f, 5.0f));  // past the end
}

TEST_CASE("moverTouches: circle case equals the legacy expression exactly") {
	Footprint2 f;
	f.pivotX = 12.5f; f.pivotY = -7.25f; f.extent = 20.0f;
	unsigned seed = 12345u;
	auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (static_cast<float>(seed >> 8) / 16777216.0f) * 120.0f - 60.0f; };
	for (int i = 0; i < 1000; ++i) {
		const float px = rnd(), py = rnd(), r = 3.0f + (rnd() + 60.0f) * 0.1f;
		const float dx = f.pivotX - px, dy = f.pivotY - py;
		float maxDist = f.extent + r;
		maxDist *= maxDist;
		CHECK(moverTouches(f, px, py, r) == (dx * dx + dy * dy < maxDist));
	}
}

TEST_CASE("blocksToScan: near a line one neighbour, corner three, mid-block none, stable order") {
	const float side = 2560.0f;
	CHECK(blocksToScan(2, 2, 1280, 1280, side, 8, 150).empty());
	const auto one = blocksToScan(2, 2, 5.0f, 1280, side, 8, 150);
	REQUIRE(one.size() == 1);
	CHECK(one[0] == 2 * 8 + 1);
	const auto corner = blocksToScan(2, 2, 5.0f, 5.0f, side, 8, 150);
	REQUIRE(corner.size() == 3);
	CHECK(corner[0] == 1 * 8 + 1);
	CHECK(corner[1] == 1 * 8 + 2);
	CHECK(corner[2] == 2 * 8 + 1);
	CHECK(blocksToScan(0, 0, 5.0f, 5.0f, side, 8, 150).empty());   // map edge: nothing outside
}

TEST_CASE("blockOfPoint matches the engine block mapping and scans the fence's block across a row line") {
	// 80 half-vertices, 20-vertex blocks, 128 wu per vertex: 8x8 blocks, row line at y = 0.
	const BlockPos mover = blockOfPoint(10.0f, -40.0f, 128.0f, 80, 20);
	CHECK(mover.row == 4);
	CHECK(mover.col == 4);
	CHECK(mover.offY == doctest::Approx(40.0f));
	const BlockPos pivot = blockOfPoint(10.0f, 0.0f, 128.0f, 80, 20);
	CHECK(pivot.row == 3);
	const auto scan = blocksToScan(mover.col, mover.row, mover.offX, mover.offY, 2560.0f, 8, 150.0f);
	REQUIRE(scan.size() >= 1);
	CHECK(std::find(scan.begin(), scan.end(), 3 * 8 + 4) != scan.end());   // the fence pivot's block
	// Negative fractions truncate toward zero before the shift (engine float2long), so (-0.5,1280) is column 4, not 3.
	const BlockPos neg = blockOfPoint(-0.5f, 1280.0f, 128.0f, 80, 20);
	CHECK(neg.col == 4);
	CHECK(neg.row == 3);
	const BlockPos negY = blockOfPoint(10.0f, -0.5f, 128.0f, 80, 20);
	CHECK(negY.row == 3);
	// Map edge cells stay inside the 8x8 grid.
	const BlockPos corner = blockOfPoint(-10240.0f, 10239.0f, 128.0f, 80, 20);
	CHECK(corner.col == 0);
	CHECK(corner.row == 0);
}

TEST_CASE("rubble opens the intact cover minus cells of another object and cells the terrain blocks") {
	using namespace mc2::rubble;
	// Intact cover of a 3x3-cell hut at rows 10-12, cols 20-22; vertices repeat cells.
	std::vector<short> own;
	for (short r = 10; r <= 12; ++r)
		for (short c = 20; c <= 22; ++c) {
			own.push_back(r); own.push_back(c);
			own.push_back(r); own.push_back(c);
		}
	const auto none = [](int, int) { return false; };
	const std::vector<short> all = rubbleCellsToOpen(std::span<const short>(own), std::span<const CellRect>(), none);
	REQUIRE(all.size() == 18);   // 9 cells, each once, in cover order
	CHECK(all[0] == 10); CHECK(all[1] == 20);
	CHECK(all[16] == 12); CHECK(all[17] == 22);

	// A standing neighbour covers column 22: none of its cells opens.
	const std::vector<CellRect> neighbour = {{9, 22, 14, 30}};
	const std::vector<short> beside = rubbleCellsToOpen(std::span<const short>(own), std::span<const CellRect>(neighbour), none);
	REQUIRE(beside.size() == 12);
	for (size_t i = 0; i < beside.size(); i += 2)
		CHECK(beside[i + 1] != 22);

	// Terrain blocks row 12: it stays closed.
	const auto row12 = [](int r, int) { return r == 12; };
	const std::vector<short> cliff = rubbleCellsToOpen(std::span<const short>(own), std::span<const CellRect>(neighbour), row12);
	REQUIRE(cliff.size() == 8);
	for (size_t i = 0; i < cliff.size(); i += 2)
		CHECK(cliff[i] != 12);

	// An empty rectangle (an object with no cover) blocks nothing; the order of the neighbours does not matter.
	const std::vector<CellRect> empties = {CellRect{}, {9, 22, 14, 30}, {12, 0, 12, 20}};
	const std::vector<CellRect> reversed = {{12, 0, 12, 20}, {9, 22, 14, 30}, CellRect{}};
	const std::vector<short> a = rubbleCellsToOpen(std::span<const short>(own), std::span<const CellRect>(empties), none);
	const std::vector<short> b = rubbleCellsToOpen(std::span<const short>(own), std::span<const CellRect>(reversed), none);
	CHECK(a == b);
	CHECK(a.size() == 10);   // 9 cells - column 22 (3) - (12,20) under the third rectangle
	// No cover, no cells.
	CHECK(rubbleCellsToOpen(std::span<const short>(), std::span<const CellRect>(neighbour), none).empty());
}

TEST_CASE("rubble terrain rule matches the mission bake: map border and 45 degree cliffs") {
	using namespace mc2::rubble;
	CHECK(quadOnMapBorder(0, 5, 100));
	CHECK(quadOnMapBorder(5, 0, 100));
	CHECK(quadOnMapBorder(99, 5, 100));
	CHECK(quadOnMapBorder(5, 99, 100));
	CHECK_FALSE(quadOnMapBorder(1, 1, 100));
	CHECK_FALSE(quadOnMapBorder(98, 98, 100));
	// 128 wu per vertex: the limit is 128 * sin(45) = 90.5.
	CHECK_FALSE(quadIsCliff(0.0f, 0.0f, 0.0f, 0.0f, 128.0f));
	CHECK_FALSE(quadIsCliff(0.0f, 90.0f, 90.0f, 90.0f, 128.0f));
	CHECK(quadIsCliff(0.0f, 91.0f, 0.0f, 0.0f, 128.0f));   // e0-e1, both layouts
	CHECK(quadIsCliff(0.0f, 0.0f, 91.0f, 0.0f, 128.0f));   // e0-e2, bottom-right layout
	CHECK(quadIsCliff(0.0f, 0.0f, 0.0f, 91.0f, 128.0f));   // e0-e3, both layouts
	CHECK(quadIsCliff(0.0f, -46.0f, 46.0f, 0.0f, 128.0f));  // e1-e2 alone, bottom-left layout
	CHECK(quadIsCliff(0.0f, -46.0f, 0.0f, 46.0f, 128.0f));  // e1-e3 alone, bottom-left layout
	CHECK_FALSE(quadIsCliff(0.0f, 0.0f, 46.0f, -46.0f, 128.0f)); // e2-e3 alone (92 apart): neither layout compares it
}

TEST_CASE("rubble terrain: a flat tile opens, a cliff tile, a deep water tile and off-map cells stay closed") {
	using namespace mc2::rubble;
	// 100 quads of 3 cells; the cliff is a 100 wu step between vertex rows 40 and 41.
	const auto heights = [](int vr, int) { return vr > 40 ? 100.0f : 0.0f; };
	CHECK_FALSE(terrainBlocksCell(30, 30, 300, 3, false, heights, 128.0f));   // flat tile (quad 10,10)
	CHECK(terrainBlocksCell(120, 30, 300, 3, false, heights, 128.0f));         // quad 40: corners at rows 40 and 41
	CHECK(terrainBlocksCell(30, 30, 300, 3, true, heights, 128.0f));           // deep water on a flat tile
	CHECK(terrainBlocksCell(-1, 30, 300, 3, false, heights, 128.0f));
	CHECK(terrainBlocksCell(30, 300, 300, 3, false, heights, 128.0f));
	CHECK(terrainBlocksCell(1, 30, 300, 3, false, heights, 128.0f));           // border quad 0
}

TEST_CASE("rubble opens only for an ordinary building that fell to this hit") {
	using namespace mc2::rubble;
	const RubbleBuilding hut{true, 100.0f, false, true, false};
	CHECK(rubbleOpens(hut));
	RubbleBuilding b = hut;
	b.damageLevel = 0.0f;                  // extraction marker: starts destroyed
	CHECK_FALSE(rubbleOpens(b));
	b = hut; b.fellThisHit = false;        // placed destroyed by the mission: its baked cells are already right
	CHECK_FALSE(rubbleOpens(b));
	b = hut; b.ordinarySubtype = false;    // wall, gate or land bridge: their own sub areas
	CHECK_FALSE(rubbleOpens(b));
	b = hut; b.closesItselfEachUpdate = true;  // GENERIC_DESTRUCTIBLE_RESOURCE_BUILDING_OBJNUM
	CHECK_FALSE(rubbleOpens(b));
	b = hut; b.marksImpassableWhenDestroyed = true;
	CHECK_FALSE(rubbleOpens(b));
}

TEST_CASE("blocksAround: the nine numbers in rising order, cut off only at the first and last block") {
	const auto around = [](int block) {
		const auto blocks = blocksAround(block, 3);
		return std::vector<int32_t>(blocks.begin(), blocks.end());
	};
	CHECK(around(4) == std::vector<int32_t>{0, 1, 2, 3, 4, 5, 6, 7, 8});
	CHECK(around(8) == std::vector<int32_t>{4, 5, 6, 7, 8});
	// Over the left and right map edge the numbers run on into the next row; block 2 even meets block 6 that way.
	CHECK(around(0) == std::vector<int32_t>{0, 1, 2, 3, 4});
	CHECK(around(2) == std::vector<int32_t>{0, 1, 2, 3, 4, 5, 6});
}
