#include "doctest.h"
#include "move_grid.h"

#include <cstring>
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
		accumulateSpecialFootprints<MockCell, MockFp, 64>(grid.data(), side, fps.data(), 2, kNone, st);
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
	accumulateSpecialFootprints<MockCell, MockFp, 64>(grid.data(), side, fps.data(), 1, kNone, st);
	CHECK(fps[0].numCells == 64);
	CHECK(st.truncatedCells == 1);
}
