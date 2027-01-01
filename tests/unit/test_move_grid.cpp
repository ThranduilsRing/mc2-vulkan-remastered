#include "doctest.h"
#include "move_grid.h"
#include "move.h"
#include "packet.h"

#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace mc2::movegrid;

namespace {
struct MockCell { unsigned char specialType; short specialID; bool passable; };
struct MockFp { short cellPositionRow, cellPositionCol, preNumCells, numCells; short cells[64][2]; };
constexpr int kNone = 0;
}

TEST_CASE("move grid: side for vertex side")
{
	CHECK(moveSideForVertexSide(60) == 180);   CHECK(moveSideForVertexSide(61) == 180);
	CHECK(moveSideForVertexSide(80) == 240);   CHECK(moveSideForVertexSide(81) == 240);
	CHECK(moveSideForVertexSide(100) == 300);  CHECK(moveSideForVertexSide(101) == 300);
	CHECK(moveSideForVertexSide(120) == 360);  CHECK(moveSideForVertexSide(121) == 360);
	CHECK(moveSideForVertexSide(240) == 720);  CHECK(moveSideForVertexSide(241) == 720);
	CHECK(moveSideForVertexSide(261) == 780);  CHECK(moveSideForVertexSide(1021) == 3060);
	CHECK(moveSideForVertexSide(62) == 0);     CHECK(moveSideForVertexSide(119) == 0);
	CHECK(moveSideForVertexSide(0) == 0);      CHECK(moveSideForVertexSide(19) == 0);
	// the old formula, kept as a regression: 357 is not a whole number of 30-cell sectors
	CHECK((120 - 1) * 3 == 357);
	CHECK(357 % 30 != 0);
}

TEST_CASE("move grid: index stays inside the exact-size grid")
{
	for (long vs : {120L, 121L}) {
		const long side = moveSideForVertexSide(vs);
		std::vector<int> v(static_cast<size_t>(side * side), 0);
		CHECK(cellIndex(side - 1, side - 1, side) == side * side - 1);
		CHECK(cellIndex(side, 0, side) == -1);
		CHECK(cellIndex(0, side, side) == -1);
		CHECK(cellIndex(-1, 5, side) == -1);
		v.at(static_cast<size_t>(cellIndex(side - 1, side - 1, side))) = 7;
		CHECK(v.at(static_cast<size_t>((side - 1) * side + (side - 1))) == 7);
	}
}

TEST_CASE("move grid: footprints ignore stale memory and clamp")
{
	const long side = 8;
	std::vector<MockCell> grid(side * side, MockCell{kNone, 0, true});
	grid[1 * side + 1] = {1, 0, true};
	grid[1 * side + 2] = {1, 0, false};   // impassable: not part of the footprint
	grid[2 * side + 3] = {1, 1, true};
	grid[3 * side + 3] = {1, 2, true};    // id == numSpecials: bad
	grid[3 * side + 4] = {1, -1, true};   // negative id: bad

	auto run = [&](int fill) {
		std::vector<MockFp> fps(2);
		std::memset(fps.data(), fill, fps.size() * sizeof(MockFp));
		FootprintStats st;
		accumulateSpecialFootprints<MockCell, MockFp, 64>(grid, side, fps, kNone, st);
		CHECK(st.badSpecialIds == 2);
		CHECK(st.truncatedCells == 0);
		CHECK(fps[0].preNumCells == 0);
		CHECK(fps[0].numCells == 1);
		CHECK(fps[0].cells[0][0] == 1);
		CHECK(fps[0].cells[0][1] == 1);
		CHECK(fps[0].cells[1][0] == 0);   // past numCells is zero
		CHECK(fps[1].numCells == 1);
		return fps;
	};
	auto a = run(0xCD), b = run(0x00);
	for (size_t i = 0; i < a.size(); ++i)   // position fields belong to the caller
		CHECK(std::memcmp(a[i].cells, b[i].cells, sizeof(a[i].cells)) == 0);
}

TEST_CASE("move grid: a 65-cell special truncates at 64")
{
	const long side = 10;
	std::vector<MockCell> grid(side * side, MockCell{kNone, 0, true});
	for (int i = 0; i < 65; ++i) grid[i] = {1, 0, true};
	std::vector<MockFp> fps(1);
	FootprintStats st;
	accumulateSpecialFootprints<MockCell, MockFp, 64>(grid, side, fps, kNone, st);
	CHECK(fps[0].numCells == 64);
	CHECK(st.truncatedCells == 1);
}

TEST_CASE("move grid: a gate area written as plain type gets the gate type and its fixed open cost")
{
	// Two areas, one door between them; the link was baked at 9999 for a plain area (blocked gate cells), as an imported map has it.
	const std::string path = (std::filesystem::temp_directory_path() / "mc2_move_grid_gate_type.pak").string();
	{
		PacketFile out;
		REQUIRE(out.create(path.c_str()) == NO_ERR);
		out.reserve(21);
		int32_t head[10] = {0x022523, 30, 30, 30, 1, 1, 2, 1, 2, 14};
		for (int i = 0; i < 10; ++i)
			REQUIRE(out.writePacket(i, reinterpret_cast<MemoryPtr>(&head[i]), sizeof(int32_t)) > 0);
		short cells[900]{};
		GlobalMapArea areas[2]{};
		for (auto& area : areas) { area.numDoors = 1; area.teamID = -1; area.open = true; }
		GlobalMapDoor doors[3]{};
		doors[0].area[1] = 1;
		doors[0].open = true;
		doors[0].numLinks[0] = doors[0].numLinks[1] = 1;
		DoorInfo info[2]{{0, 0}, {0, 1}};
		DoorLink links[3]{};
		links[0].cost = 9999;
		links[0].openCost = 9999;
		DoorLink scratch[2]{};
		auto write = [&](int packet, auto& value) { REQUIRE(out.writePacket(packet, reinterpret_cast<MemoryPtr>(&value), sizeof(value)) > 0); };
		write(10, cells);
		write(11, areas);
		write(12, info[0]);
		write(13, info[1]);
		write(14, doors);
		write(15, links);
		write(16, links);
		for (int p = 17; p < 21; ++p)
			write(p, scratch);
		out.close();
	}
	PacketFile in;
	REQUIRE(in.open(path.c_str()) == NO_ERR);
	auto map = std::make_unique<GlobalMap>();
	REQUIRE(map->init(&in, 0, true) == 21);
	in.close();
	std::filesystem::remove(path);
	REQUIRE_FALSE(map->badLoad);

	CHECK(map->areas[1].type != AREA_TYPE_GATE);
	map->setAreaType(-1, AREA_TYPE_GATE);   // out of range: ignored
	map->setAreaType(2, AREA_TYPE_GATE);
	CHECK(map->areas[0].type != AREA_TYPE_GATE);
	map->setAreaType(1, AREA_TYPE_GATE);
	CHECK(map->areas[1].type == AREA_TYPE_GATE);
	CHECK(map->areas[0].type != AREA_TYPE_GATE);
	CHECK(map->doors_links[0][0][0].openCost == 10);
	CHECK(map->doors_links[0][1][0].openCost == 10);
}
