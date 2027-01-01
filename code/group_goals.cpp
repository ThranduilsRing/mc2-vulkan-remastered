// MoverGroup: the move / jump goal-cell searches (calcMoveGoals, calcJumpGoals).
// Declared in the class headers; shared names in group_internal.h.
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include "group_internal.h"
#include "mc2fmt.h"
#include <vector>


//---------------------------------------------------------------------------

constexpr auto JUMPMAP_TILE_DIM = 3;
constexpr auto JUMPMAP_CELL_DIM = MAPCELL_DIM * JUMPMAP_TILE_DIM;

//---------------------------------------------------------------------------

long MoverGroup::calcMoveGoals (glm::vec3 goal, long numMovers, glm::vec3* goalList) {

	if ( !numMovers ) // 07/24/HKG: crashes if no movers
		return 0;

	if (!goalMap) {
		goalMap = static_cast<GoalMapNode*>(std::malloc(sizeof(GoalMapNode) * GOALMAP_DIM * GOALMAP_DIM));
		if (!goalMap)
			Fatal(0, " MoverGroup.calcMoveGoals: unable to malloc goalMap ");
	}

	if (!GameMap)
		return(-1);

	int goalRow = 0, goalCol = 0;
	land->worldToCell(goal, goalRow, goalCol);
	return mc2::goal_search::calcMoveGoals(goalMap, goalRow, goalCol, numMovers, goalList, *GameMap, *land, static_cast<short>(COST_BLOCKED));
}

//---------------------------------------------------------------------------

long MoverGroup::calcJumpGoals (glm::vec3 goal, long numMovers, glm::vec3* goalList, GameObjectPtr DFATarget, MoverPtr* jumpers) {

	long numJumping = 0;

	//-----------------------------
	// First, build the jump map...
	long jumpMap[JUMPMAP_CELL_DIM][JUMPMAP_CELL_DIM];

	//------------------------------------------------------------
	// The initial goal tile is placed at the center of the map...
	int goalCell[2]{};
	land->worldToCell(goal, goalCell[0], goalCell[1]);

	int mapCellUL[2]{};
	mapCellUL[0] = goalCell[0] - JUMPMAP_CELL_DIM / 2;
	mapCellUL[1] = goalCell[1] - JUMPMAP_CELL_DIM / 2;

	// -1 = OPEN
	// -2 = BLOCKED
	// 0 thru # = already selected for that # mover in the group
	for (long r = 0; r < JUMPMAP_CELL_DIM; r++)
		for (long c = 0; c < JUMPMAP_CELL_DIM; c++) {
			long cellRow = mapCellUL[0] + r;
			long cellCol = mapCellUL[1] + c;
			if (GameMap->inBounds(cellRow, cellCol)) {
				MapCellPtr mapCell = GameMap->getCell(cellRow, cellCol);

				//-----------------------
				// Tile (terrain) type...
				//long tileType = curTile.getTileType();
				if (!mapCell->getPassable())
					jumpMap[r][c] = -2;
				else
					jumpMap[r][c] = -1;

#ifdef USE_OVERLAYS_IN_MC2
				long overlay = mapCell->getOverlay();
				if (OverlayIsBridge[overlay]) {
					switch (overlay) {
						case OVERLAY_WATER_BRIDGE_NS:
						case OVERLAY_RAILROAD_WATER_BRIDGE_NS:
							jumpMap[row][col] = -2;
							jumpMap[row][col + 2] = -2;
							jumpMap[row + 1][col] = -2;
							jumpMap[row + 1][col + 2] = -2;
							jumpMap[row + 2][col] = -2;
							jumpMap[row + 2][col + 2] = -2;
							break;
						case OVERLAY_WATER_BRIDGE_EW:
						case OVERLAY_RAILROAD_WATER_BRIDGE_EW:
							jumpMap[row][col] = -2;
							jumpMap[row][col + 1] = -2;
							jumpMap[row][col + 2] = -2;
							jumpMap[row + 2][col] = -2;
							jumpMap[row + 2][col + 1] = -2;
							jumpMap[row + 2][col + 2] = -2;
							break;
						case OVERLAY_WATER_BRIDGE_NS_DESTROYED:
						case OVERLAY_RAILROAD_WATER_BRIDGE_NS_DESTROYED:
						case OVERLAY_WATER_BRIDGE_EW_DESTROYED:
						case OVERLAY_RAILROAD_WATER_BRIDGE_EW_DESTROYED:
							jumpMap[row][col] = -2;
							jumpMap[row][col + 1] = -2;
							jumpMap[row][col + 2] = -2;
							jumpMap[row + 1][col] = -2;
							jumpMap[row + 1][col + 1] = -2;
							jumpMap[row + 1][col + 2] = -2;
							jumpMap[row + 2][col] = -2;
							jumpMap[row + 2][col + 1] = -2;
							jumpMap[row + 2][col + 2] = -2;
							break;
					}
				}
#endif
				}
			else
				jumpMap[r][c] = -2;
		}

	for (int i = 0, numMovers = ObjectManager->getNumMovers(); i < numMovers; ++i) {
		MoverPtr mover = ObjectManager->getMover(i);
		if ((mover->getObjectClass() != ELEMENTAL) && (mover != DFATarget) && !mover->isDisabled()) {
			int mapCellRow = 0, mapCellCol = 0;
			mover->getCellPosition(mapCellRow, mapCellCol);
			mapCellRow -= mapCellUL[0];
			mapCellCol -= mapCellUL[1];
			if (inMapBounds(mapCellRow, mapCellCol, JUMPMAP_CELL_DIM, JUMPMAP_CELL_DIM))
				jumpMap[mapCellRow][mapCellCol] = -2;
		}
	}

	//-----------------------------------------------------------------
	// Each jumper gets the open cell nearest the goal that lies inside its own range; one without stays (goal -99999)...
	std::vector<glm::vec3> from(numMovers);
	std::vector<float> range(numMovers);
	for (long i = 0; i < numMovers; ++i) {
		const bool known = !jumpers || jumpers[i];   // a member that no longer exists has no range and stays
		from[i] = jumpers && known ? jumpers[i]->getPosition() : goal;
		range[i] = !known ? -1.0f : jumpers ? jumpers[i]->getJumpRange() : 1.0e9f;
	}
	numJumping = mc2::goal_search::calcJumpGoals(&jumpMap[0][0], JUMPMAP_CELL_DIM, mapCellUL[0], mapCellUL[1], goalCell[0], goalCell[1],
		numMovers, goalList, from.data(), range.data(), *land);

	return(numJumping);
}

//---------------------------------------------------------------------------

long MoverGroup::calcJumpGoals (glm::vec3 goal, glm::vec3* goalList, GameObjectPtr DFATarget) {

	MoverPtr jumpers[MAX_MOVERS];
	getMovers(jumpers);
	return(calcJumpGoals(goal, numMovers, goalList, DFATarget, jumpers));
}
