#pragma once
// MOVE grid pitch and special-area footprint helpers shared by the editor save and the object markers.
#include <cstdint>
#include <span>

struct _ScenarioMapCellInfo;

namespace mc2::movegrid {

// MOVE grid width for a terrain of vertexSide vertices: whole 20-vertex blocks, 3 cells per vertex.
// 0 = not representable (vertexSide must be 20k or 20k+1).
constexpr long moveSideForVertexSide(long vertexSide)
{
	const long r = vertexSide % 20;
	return (vertexSide >= 20 && (r == 0 || r == 1)) ? (vertexSide / 20) * 20 * 3 : 0;
}

// Row-major index into a side x side grid, -1 when outside (never wraps into the next row).
constexpr long cellIndex(long r, long c, long side)
{
	return (r < 0 || c < 0 || r >= side || c >= side) ? -1 : r * side + c;
}

struct MoveCellGrid {
	_ScenarioMapCellInfo* cells;
	long side;
};

struct FootprintStats {
	long truncatedCells = 0;
	long badSpecialIds = 0;
};

// Rebuild each footprint's cell list from the marked grid. preNumCells and numCells start at 0;
// a special with more than MaxCells passable cells is truncated, an id outside [0, numSpecials) is skipped.
template <class Cell, class FootPrint, int MaxCells>
void accumulateSpecialFootprints(std::span<const Cell> grid, long side, std::span<FootPrint> fps,
                                 int specialNone, FootprintStats& st)
{
	const long numSpecials = static_cast<long>(fps.size());
	for (long i = 0; i < numSpecials; ++i) {
		fps[i].preNumCells = 0;
		fps[i].numCells = 0;
		for (int k = 0; k < MaxCells; ++k) {
			fps[i].cells[k][0] = 0;
			fps[i].cells[k][1] = 0;
		}
	}
	for (long r = 0; r < side; ++r) {
		for (long c = 0; c < side; ++c) {
			const Cell& cell = grid[static_cast<size_t>(cellIndex(r, c, side))];
			if (cell.specialType == specialNone || !cell.passable)
				continue;
			if (cell.specialID < 0 || cell.specialID >= numSpecials) {
				++st.badSpecialIds;
				continue;
			}
			FootPrint& fp = fps[cell.specialID];
			if (fp.numCells >= MaxCells) {
				++st.truncatedCells;
				continue;
			}
			fp.cells[fp.numCells][0] = static_cast<short>(r);
			fp.cells[fp.numCells][1] = static_cast<short>(c);
			++fp.numCells;
		}
	}
}

} // namespace mc2::movegrid
