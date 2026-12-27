#pragma once
// Pure goal-cell search of MoverGroup::calcMoveGoals, shared with the offline unit tests.

#include "math/glm_config.h"
#include "open_heap.h"

#include <algorithm>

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

template <class Map, class Land>
inline long calcMoveGoals (GoalMapNode* goalMap, int goalRow, int goalCol, long numMovers, glm::vec3* goalList,
	Map& map, Land& land, short blockedCost) {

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
				if (bestMapNode->flags & GOALFLAG_AVAILABLE) {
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

} // namespace mc2::goal_search
