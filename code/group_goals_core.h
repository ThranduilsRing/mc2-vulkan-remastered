#pragma once
// Pure goal-cell search of MoverGroup::calcMoveGoals, shared with the offline unit tests.

#include "math/glm_config.h"
#include "jump_target.h"
#include "open_heap.h"

#include <algorithm>
#include <cstddef>
#include <vector>

inline constexpr int GOALFLAG_OPEN = 1;
inline constexpr int GOALFLAG_CLOSED = 2;
inline constexpr int GOALFLAG_AVAILABLE = 4;
inline constexpr int GOALFLAG_NO_NEIGHBORS = 8;
inline constexpr int GOALFLAG_MOVER_HERE = 16;

struct _GoalMapNode {
	short				cost;
	unsigned char		flags;
	long				g;

	void setFlag (unsigned char flag) {
		flags |= flag;
	}

	void clearFlag (unsigned char flag) {
		flags &= (flag ^ 0xFFFFFFFF);
	}
}; using GoalMapNode = _GoalMapNode;

constexpr int GOALMAP_DIM = 61;

inline bool inMapBounds (long r, long c, long mapHeight, long mapWidth) {

	return((r >= 0) && (r < mapHeight) && (c >= 0) && (c < mapWidth));
}

namespace mc2::goal_search {

struct AllCellsAvailable {
	bool operator()(long, long) const { return true; }
};

// available(row, col): false keeps a cell from being handed out while the search still walks over it.
template <class Map, class Land, class Available = AllCellsAvailable>
inline long calcMoveGoals (GoalMapNode* goalMap, int goalRow, int goalCol, long numMovers, glm::vec3* goalList,
	Map& map, Land& land, short blockedCost, Available available = {}) {

	if (!numMovers)
		return 0;

	auto nodeAt = [goalMap](int r, int c) -> GoalMapNode& {
		return goalMap[r * GOALMAP_DIM + c];
	};

	const int halfExtent = GOALMAP_DIM / 2;
	const int topLeftRow = goalRow - halfExtent;
	const int topLeftCol = goalCol - halfExtent;
	int cellsInMap = 0;
	for (int r = 0; r < GOALMAP_DIM; ++r)
		for (int c = 0; c < GOALMAP_DIM; ++c) {
			GoalMapNode& node = nodeAt(r, c);
			if (!inMapBounds(topLeftRow + r, topLeftCol + c, map.height, map.width)) {
				node.cost = blockedCost;
				node.flags = 0;
				node.g = 0;
				continue;
			}
			cellsInMap++;
			node.cost = map.getPassable(topLeftRow + r, topLeftCol + c) ? 100 : blockedCost;
			node.flags = GOALFLAG_AVAILABLE + GOALFLAG_NO_NEIGHBORS;
			node.g = 0;
		}

	mc2::OpenHeap openHeap(std::min(cellsInMap, 4 * GOALMAP_DIM));

	int curRow{halfExtent};
	int curCol{halfExtent};

	GoalMapNode* curMapNode = &nodeAt(curRow, curCol);

	PQNode initialVertex{};
	initialVertex.key = curMapNode->g;
	initialVertex.id = curRow * GOALMAP_DIM + curCol;
	initialVertex.row = curRow;
	initialVertex.col = curCol;
	openHeap.clear();
	openHeap.insert(initialVertex);
	curMapNode->setFlag(GOALFLAG_OPEN);

	long numGoalsFound = 0;
	while (!openHeap.isEmpty()) {

		PQNode bestPQNode = openHeap.popMin().value();
		curRow = bestPQNode.row;
		curCol = bestPQNode.col;
		GoalMapNode* bestMapNode = &nodeAt(curRow, curCol);
		bestMapNode->clearFlag(GOALFLAG_OPEN);

		bestMapNode->setFlag(GOALFLAG_CLOSED);

		bool markNeighbors = false;
		if (bestMapNode->cost < blockedCost)
			if (bestMapNode->flags & GOALFLAG_NO_NEIGHBORS)
				if ((bestMapNode->flags & GOALFLAG_AVAILABLE) && available(topLeftRow + curRow, topLeftCol + curCol)) {
					bestMapNode->clearFlag(GOALFLAG_AVAILABLE);
					land.cellToWorld(topLeftRow + curRow, topLeftCol + curCol, goalList[numGoalsFound++]);
					markNeighbors = true;
				}
		if (numGoalsFound == numMovers)
			break;

		if (markNeighbors) {
			static long cellShift[8][2] = {{-1, 0}, {-1, 1}, {0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}};
			for (auto & cellShiftElem : cellShift) {
				long nRow = curRow + cellShiftElem[0];
				long nCol = curCol + cellShiftElem[1];
				if (inMapBounds(nRow, nCol, GOALMAP_DIM, GOALMAP_DIM))
					nodeAt(nRow, nCol).clearFlag(GOALFLAG_NO_NEIGHBORS);
			}
		}

		long bestNodeG = bestMapNode->g;
		for (long dir = 0; dir < 4; dir++) {
			static long cellShift[4][2] = {{-1, 0}, {0, 1}, {1, 0}, {0, -1}};
			long succRow = curRow + cellShift[dir][0];
			long succCol = curCol + cellShift[dir][1];
			if (inMapBounds(succRow, succCol, long{GOALMAP_DIM}, long{GOALMAP_DIM})) {
				GoalMapNode* succMapNode = &nodeAt(succRow, succCol);
				if (succMapNode->cost < blockedCost) {
					long succNodeG = bestNodeG + succMapNode->cost;
					if ((succMapNode->flags & (GOALFLAG_OPEN + GOALFLAG_CLOSED)) == 0) {
						succMapNode->g = succNodeG;
						PQNode succPQNode;
						succPQNode.key = succMapNode->g;
						succPQNode.id = succRow * GOALMAP_DIM + succCol;
						succPQNode.row = succRow;
						succPQNode.col = succCol;
						openHeap.insert(succPQNode);
						succMapNode->setFlag(GOALFLAG_OPEN);
					}
				}
			}
		}
	}

	return(numGoalsFound);
}

// n cells around (originRow, originCol) for units that start there: passable, free of movers, all different, nearest first.
// Fewer open cells than n gives fewer points, never a blocked one. Reads only the map and `occupied`, so both PCs get the same list.
template <class Map, class Land, class Occupied>
inline std::vector<glm::vec3> spawnCells(int originRow, int originCol, long n, Map& map, Land& land, Occupied occupied) {
	std::vector<GoalMapNode> goalMap(static_cast<std::size_t>(GOALMAP_DIM) * GOALMAP_DIM);
	std::vector<glm::vec3> cells(n > 0 ? static_cast<std::size_t>(n) : 0);
	const auto isFree = [&occupied](long r, long c) { return !occupied(r, c); };
	cells.resize(static_cast<std::size_t>(calcMoveGoals(goalMap.data(), originRow, originCol, n, cells.data(), map, land, short{10000}, isFree)));
	return cells;
}

// The landing cells of a group jump. jumpMap is a dim x dim grid (row-major) with its upper left cell at (ulRow, ulCol):
// -1 open, -2 blocked. Jumper i, in order, takes the open cell nearest the goal (ring by ring) that lies inside its own range,
// and closes it. A jumper with no such cell gets -99999 in goalList and refused[i] set: it stays. Returns the jumpers placed.
template <class Land>
inline long calcJumpGoals(long* jumpMap, int dim, int ulRow, int ulCol, int goalRow, int goalCol, long numMovers,
	glm::vec3* goalList, const glm::vec3* from, const float* range, Land& land, bool* refused = nullptr) {

	long numJumping = 0;
	for (long i = 0; i < numMovers; ++i) {
		bool taken = false;
		const auto tryCell = [&](int dr, int dc) {
			if (taken)
				return;
			const int r = goalRow - ulRow + dr, c = goalCol - ulCol + dc;
			if (!inMapBounds(r, c, dim, dim) || jumpMap[r * dim + c] != -1)
				return;
			glm::vec3 point{};
			land.cellToWorld(ulRow + r, ulCol + c, point);
			if (!jumpInRange(from[i], point, range[i]))
				return;
			jumpMap[r * dim + c] = i;
			goalList[i] = point;
			taken = true;
		};
		tryCell(0, 0);
		for (int ring = 1; ring <= dim / 2 && !taken; ++ring) {
			for (int c = -(ring - 1); c <= ring; ++c) tryCell(-ring, c);
			for (int r = -ring + 1; r <= ring; ++r) tryCell(r, ring);
			for (int c = ring - 1; c >= -ring; --c) tryCell(ring, c);
			for (int r = ring - 1; r >= -ring; --r) tryCell(r, -ring);
		}
		if (taken) {
			++numJumping;
		} else {
			goalList[i] = glm::vec3(-99999.0f);
			if (refused)
				refused[i] = true;
		}
	}
	return numJumping;
}

} // namespace mc2::goal_search
