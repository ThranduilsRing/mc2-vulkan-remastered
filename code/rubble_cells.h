// Which move cells the rubble of a destroyed ordinary building opens: pure rules, no engine types.
// Trigger paths: code/rubble_cells.h, code/bldng.cpp (Building::handleWeaponHit).
#pragma once
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace mc2::rubble {

// An inclusive cell rectangle (TerrainObject::cellFootprint: minRow, minCol, maxRow, maxCol). Empty when max < min.
struct CellRect {
	int minRow = 0, minCol = 0, maxRow = -1, maxCol = -1;
	bool contains(int r, int c) const { return r >= minRow && r <= maxRow && c >= minCol && c <= maxCol; }
};

// The mission bake (editor/EditorData_save.cpp) closes every move cell of a terrain quad on the map border or on a cliff.
inline bool quadOnMapBorder(int quadRow, int quadCol, int quadsPerSide)
{
	return quadRow <= 0 || quadCol <= 0 || quadRow >= quadsPerSide - 1 || quadCol >= quadsPerSide - 1;
}

// A cliff: one of the quad's corner differences above worldUnitsPerVertex * sin(45 deg), the editor's default CliffTerrainAngle
// (a constant, not a libm call: both PCs of a match must decide the same). The bake checks one of two
// diagonal layouts per quad; this tests both, so a quad either layout calls a cliff stays closed. e0..e3: corner elevations
// at (r,c), (r+1,c), (r+1,c+1), (r,c+1).
inline bool quadIsCliff(float e0, float e1, float e2, float e3, float worldUnitsPerVertex)
{
	const float limit = worldUnitsPerVertex * 0.70710678f;
	const float d[] = {std::fabs(e0 - e1), std::fabs(e0 - e2), std::fabs(e0 - e3), std::fabs(e1 - e2), std::fabs(e1 - e3)};
	for (float v : d)
		if (v > limit)
			return true;
	return false;
}

// A cell the rubble keeps closed for the terrain: off the map, deep water, or a quad the bake closed (border or cliff).
// elevationAt(vertexRow, vertexCol) -> float: the game's terrain heights (land->getTerrainElevation).
template <class ElevationAt>
bool terrainBlocksCell(int row, int col, int cellsPerSide, int cellsPerQuad, bool deepWater, ElevationAt elevationAt,
	float worldUnitsPerVertex)
{
	if (row < 0 || col < 0 || row >= cellsPerSide || col >= cellsPerSide || deepWater)
		return true;
	const int qr = row / cellsPerQuad, qc = col / cellsPerQuad;
	if (quadOnMapBorder(qr, qc, cellsPerSide / cellsPerQuad))
		return true;
	return quadIsCliff(elevationAt(qr, qc), elevationAt(qr + 1, qc), elevationAt(qr + 1, qc + 1), elevationAt(qr, qc + 1),
		worldUnitsPerVertex);
}

// What decides whether a building's rubble opens its ground. Only the building type and this hit: no LOD, camera or
// server branch, so both PCs of a match decide alike.
struct RubbleBuilding {
	bool fellThisHit = false;                   // stood until this weapon hit (not placed destroyed by the mission)
	float damageLevel = 0.0f;                   // type damage level; 0 = starts destroyed (extraction markers)
	bool marksImpassableWhenDestroyed = false;  // the type says its rubble blocks
	bool ordinarySubtype = false;               // BUILDING_SUBTYPE_NONE: no wall, gate or land bridge (they own sub areas)
	bool closesItselfEachUpdate = false;        // GENERIC_DESTRUCTIBLE_RESOURCE_BUILDING_OBJNUM re-marks its cells
};

inline bool rubbleOpens(const RubbleBuilding& b)
{
	return b.fellThisHit && b.damageLevel > 0.0f && !b.marksImpassableWhenDestroyed && b.ordinarySubtype
		&& !b.closesItselfEachUpdate;
}

// ownCells: (row, col) pairs of the intact building's stock collision cover (type shape, position, rotation).
// others: the cell rectangles of every other object nearby, standing or fallen, so the answer never depends on which building
// fell first. -> (row, col) pairs to open, each cell once,
// in the order of ownCells: no cell of another object, no cell the terrain blocks.
template <class TerrainBlocked>
std::vector<short> rubbleCellsToOpen(std::span<const short> ownCells, std::span<const CellRect> others, TerrainBlocked terrainBlocked)
{
	std::vector<short> out;
	for (size_t i = 0; i + 1 < ownCells.size(); i += 2) {
		const short r = ownCells[i], c = ownCells[i + 1];
		bool skip = false;
		for (size_t j = 0; !skip && j + 1 < out.size(); j += 2)
			skip = out[j] == r && out[j + 1] == c;
		for (const CellRect& o : others)
			skip = skip || o.contains(r, c);
		if (skip || terrainBlocked(static_cast<int>(r), static_cast<int>(c)))
			continue;
		out.push_back(r);
		out.push_back(c);
	}
	return out;
}

}
