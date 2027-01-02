// GameObject: block and vertex lookup, facing, relative position, set position, distances and the line of sight tests.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "gameobj_internal.h"


//---------------------------------------------------------------------------

void GameObject::getBlockAndVertexNumber (int& blockNum, int& vertexNum) {	// from the position; terrain objects return stored numbers

	Assert(Terrain::worldUnitsPerVertex==128,0," Optimizations now broken ");

	// What is our block and vertex number?
	long mx = (float2long(position.x) >> 7) + Terrain::halfVerticesMapSide;
	long blockX = float2long(mx * Terrain::oneOverVerticesBlockSide);

	long my = Terrain::halfVerticesMapSide - ((float2long(position.y) >> 7) + 1);
	long blockY = float2long(my * Terrain::oneOverVerticesBlockSide);

	blockNum = blockX + (blockY * Terrain::blocksMapSide);

	long vertexX = mx - (blockX * Terrain::verticesBlockSide);
	long vertexY = my - (blockY * Terrain::verticesBlockSide);

	vertexNum = vertexX + (vertexY * Terrain::verticesBlockSide);
}	

//---------------------------------------------------------------------------

float GameObject::relFacingTo (glm::vec3 goal, long bodyLocation) {

	glm::vec3 facingVec = getRotationVector();

	glm::vec3 goalVec;
	goalVec = goal - position;

	float angle = angle_from(facingVec, goalVec);

	//--------------------------------
	// Get sign of relative angle.
	float z = (facingVec.x * goalVec.y) - (facingVec.y * goalVec.x);
	if (z > 0.0f)
		angle = -angle;
	
	return(angle);
}

//---------------------------------------------------------------------------

glm::vec3 GameObject::relativePosition (float angle, float distance, unsigned long flags) {

	//--------------------------------------------------------
	// Note that the angle should be -180 <= angle <= 180, and
	// the distance is in meters...

#ifdef USE_ROTATION
	Stuff::Vector2DOf<float> curPos;
	curPos.x = position.x;
	curPos.y = position.y;

	distance *= -worldUnitsPerMeter;
	Stuff::Vector2DOf<float> shiftVect;

	//--------------------------------------------
	// Absolute facing, based upon north facing...
	shiftVect.x = 0.0;
	shiftVect.y = 1.0;

	float tx = shiftVect.x;
	float sine = mc2::sim::math::sin(angle);
	float cosine = mc2::sim::math::cos(angle);

	shiftVect.x *= cosine;
	shiftVect.x += (shiftVect.y * sine);

	shiftVect.y *= cosine;
	shiftVect.y -= (tx * sine);

	//shiftVect.rotate(angle);
	shiftVect *= distance;

	Stuff::Vector2DOf<float> relPos;
	relPos.x = curPos.x + shiftVect.x;
	relPos.y = curPos.y + shiftVect.y;

	Stuff::Vector2DOf<float> start2d;
	Stuff::Vector2DOf<float> goal2d;
	Stuff::Vector2DOf<float> deltaVector;
	if (flags & RELPOS_FLAG_PASSABLE_START) {
		start2d  = curPos;
		goal2d = relPos;
		}
	else {
		start2d = relPos;
		goal2d = curPos;
	}

	deltaVector.x= goal2d.x - start2d.x;
	deltaVector.y = goal2d.y - start2d.y;

	//-------------------------------------------------------------
	// First, we need to calc the delta vector--how much we extend
	// the ray everytime we check the map cell for clear placement.
	deltaVector.normalize();
	float cellLength = Terrain::metersPerVertex / static_cast<float>(MAPCELL_DIM);
	cellLength *= 0.5;
	deltaVector *= cellLength;
	if (deltaVector.magnitude() == 0.0)
		return(curPos);

	//-------------------------------------------------
	// Determine the max length the ray must be cast...
	float maxLength = start2d.distance_from(goal2d);

	//------------------------------------------------------------
	// We'll start at the target, and if it's blocked, we'll move
	// toward our start location, looking for the first valid/open
	// cell...
	Stuff::Vector2DOf<float> curPoint = start2d;
	Stuff::Vector2DOf<float> curRay;
	curRay.zero();
	float rayLength = 0.0;

	long tileR, tileC, cellR, cellC;
	glm::vec3 curPoint3d;
	curPoint3d.init(curPoint.x, curPoint.y, 0.0);
	GameMap->worldToMapPos(curPoint3d, tileR, tileC, cellR, cellC);
	bool cellClear = GameMap->cellPassable(tileR, tileC, cellR, cellC);

	Stuff::Vector2DOf<float> lastGoodPoint = curPoint;
	if (flags & RELPOS_FLAG_PASSABLE_START)
		while (cellClear && (rayLength < maxLength)) {
			lastGoodPoint = curPoint;
			curPoint += deltaVector;
			curRay = curPoint - start2d;
			rayLength = curRay.magnitude();

			curPoint3d.init(curPoint.x, curPoint.y, 0.0);
			GameMap->worldToMapPos(curPoint3d, tileR, tileC, cellR, cellC);
			cellClear = GameMap->cellPassable(tileR, tileC, cellR, cellC);
		}
	else
		while (!cellClear && (rayLength < maxLength)) {
			lastGoodPoint = curPoint;
			curPoint += deltaVector;
			curRay = curPoint - start2d;
			rayLength = curRay.magnitude();

			curPoint3d.init(curPoint.x, curPoint.y, 0.0);
			GameMap->worldToMapPos(curPoint3d, tileR, tileC, cellR, cellC);
			cellClear = GameMap->cellPassable(tileR, tileC, cellR, cellC);
		}

	curPoint3d.init(lastGoodPoint.x, lastGoodPoint.y, 0.0);
	curPoint3d.z = GameMap->getTerrainElevation(curPoint3d);
	return(curPoint3d);
#else
	return(position);
#endif
}

//---------------------------------------------------------------------------

void GameObject::setPosition (const glm::vec3& newPosition, bool calcPositions) {
	if (position != newPosition) markTerrainPoseDirty();
	if (ObjectManager) ObjectManager->invalidateSpatialGrid(!isMover());

	position = newPosition;

	if (calcPositions) {
		int tileRow = 0, tileCol = 0;			// tile under the object
		int newCellRow = 0, newCellCol = 0;		// cell inside that tile
		land->worldToTileCell(position, tileRow, tileCol, newCellRow, newCellCol);
		cellPositionRow = newCellRow + tileRow * MAPCELL_DIM;
		cellPositionCol = newCellCol + tileCol * MAPCELL_DIM;

		d_vertexNum = tileRow * Terrain::realVerticesMapSide + tileCol;
	}

	// GameMap can be NULL when a mission was saved without MOVE data and the
	// blank-MOVE synthesis in Mission::init also failed (oversized map).
	// Skip the bounds check rather than crash; position is still set above.
	//
	// When the map exceeds MAX_MAP_CELL_WIDTH the synthesized MOVE grid is
	// clamped smaller than the terrain cell range, so objects legitimately sit
	// beyond GameMap's extent. The "off map" assert is only meaningful when the
	// grid actually covers the terrain — otherwise it spams every frame.
	if (GameMap) {
		long terrainCells = (Terrain::realVerticesMapSide - 1) * MAPCELL_DIM;
		bool gridCoversTerrain = (GameMap->getHeight() >= terrainCells) &&
		                         (GameMap->getWidth()  >= terrainCells);
		if (gridCoversTerrain) {
			Assert((cellPositionRow >= 0) && (cellPositionRow < GameMap->getHeight()), 0, " Object moved off map ");
			Assert((cellPositionCol >= 0) && (cellPositionCol < GameMap->getWidth()), 0, " Object moved off map ");
		}
	}
}

//---------------------------------------------------------------------------

void GameObject::setExists(bool set) {
	if (getExists() != set) {
		markTerrainPresentationDirty();
		if (mc2::world_trace::enabled())
			mc2::world_trace::event(set ? "spawn" : "remove", this);
		if (ObjectManager) ObjectManager->invalidateEntity(handle, this);
	}
	if (set) flags |= OBJECT_FLAG_EXISTS;
	else flags &= (OBJECT_FLAG_EXISTS ^ 0xFFFFFFFF);
}

float GameObject::distanceFrom (glm::vec3 goal) {

	glm::vec3 result;
	result.x = position.x - goal.x;
	result.y = position.y - goal.y;
	result.z = 0.0;
	return((glm::length(result) * metersPerWorldUnit));
}

//---------------------------------------------------------------------------

// Distance in cells: the larger of the row and the column offset.
static long cellDistance (int fromRow, int fromCol, int toRow, int toCol) {

	return(std::max(std::abs(toRow - fromRow), std::abs(toCol - fromCol)));
}

//---------------------------------------------------------------------------

long GameObject::cellDistanceFrom (glm::vec3 goal) {

	int goalRow = 0, goalCol = 0;
	land->worldToCell(goal, goalRow, goalCol);
	return(cellDistance(cellPositionRow, cellPositionCol, goalRow, goalCol));
}

//---------------------------------------------------------------------------

long GameObject::cellDistanceFrom (GameObjectPtr obj) {

	return(cellDistance(cellPositionRow, cellPositionCol, obj->cellPositionRow, obj->cellPositionCol));
}

//---------------------------------------------------------------------------

long GameObject::getLineOfSightNodes (long eyeCellRow, long eyeCellCol, long* cells) {

	cells[0] = cellPositionRow;
	cells[1] = cellPositionCol;
	return(1);
}

//---------------------------------------------------------------------------

bool GameObject::lineOfSight (glm::vec3 point) {

	glm::vec3 firingPosition = getLOSPosition();
	glm::vec3 targetPosition = point;
	
	bool LOSclear = false;
	if (land->IsGameSelectTerrainPosition(point))
		LOSclear = Team::lineOfSight(firingPosition, targetPosition, getTeamId(), 15.0);
	
	return(LOSclear);
}

//---------------------------------------------------------------------------

// B7o.2: was `inline` here. The virtual's only emitter was the vtable instance gameobj.cpp used to produce through the by-value
// GameObject::set; with that gone the inline body was never instantiated (LNK2001). A virtual defined in a .cpp is an ordinary external function.
float GameObject::lineOfSightRange() {
	//Figure out altitude above minimum terrain altitude and look up in table.
	float baseElevation = MapData::waterDepth;
	if (MapData::waterDepth < Terrain::userMin)
		baseElevation = Terrain::userMin;

	float altitude = position.z - baseElevation;
	float altitudeIntegerRange = (Terrain::userMax - baseElevation) * 0.00390625f;
	long altLevel = 0;
	if (altitudeIntegerRange > Stuff::SMALL)
		altLevel = altitude / altitudeIntegerRange;
	
	altLevel = std::max<decltype(altLevel)>(altLevel, 0);

	altLevel = std::min<decltype(altLevel)>(altLevel, 255);

	float radius = visualRangeTable[altLevel];
	
	//Scouting specialty skill.
	if (isMover())
	{
		MoverPtr mover = static_cast<MoverPtr>(this);
		if (mover->pilot && mover->pilot->isScout())
			radius += (radius * 0.2f);
			
		radius *= mover->getLOSFactor();
	}

	return radius * 25.0f * worldUnitsPerMeter;
}

bool GameObject::lineOfSight (GameObjectPtr target, float startExtRad)
{
	ZoneScopedN("GameLogic.LOS.Update");
	if (!target) return false;
	glm::vec3 distance = target->getPosition() - getPosition();
	float dist = glm::length(distance);
	if (dist > lineOfSightRange())
	{
		return false;
	}
		
	//--------------------------------------------------------------------------
	// For now, we hardcode the "height" of the firer and target (to 10 meters).
	// Easily changed when we add a height field to the object class...
	if (target->isMover()) 
	{
		if (isMover() && ObjectManager->useMoverLineOfSightTable) 
		{
			long index = (handle * ObjectManager->maxMovers) + target->handle;
			uint16_t& losCell = ObjectManager->moverLineOfSightTable[index];
			if (mc2::losEpochState(losCell, ObjectManager->moverLosEpoch) == 0)
			{
				bool los = Team::lineOfSight(SensorSystemManager::losPosition(this), SensorSystemManager::losPosition(target), getTeamId(), target->getAppearRadius(), startExtRad);
				if (los) 
				{
					losCell = mc2::losEpochCell(ObjectManager->moverLosEpoch, true);
					//Inverse is NOT always true!!!!
					// I can demonstrate a case!!
					// -fs
				   // ObjectManager->moverLineOfSightTable[(target->handle * ObjectManager->maxMovers) + handle] = 1;
				}
				else 
				{
					losCell = mc2::losEpochCell(ObjectManager->moverLosEpoch, false);
					// ObjectManager->moverLineOfSightTable[(target->handle * ObjectManager->maxMovers) + handle] = 0;
				}
			}
			
			if (mc2::losEpochState(losCell, ObjectManager->moverLosEpoch) == 2)
			{
				return true;
			}
			else
			{
				return false;
			}
		}
		
		if (Team::lineOfSight(getLOSPosition(), target->getLOSPosition(), getTeamId(), target->getAppearRadius(), startExtRad))
		{
			return(true);
		}
		else
		{
			return(false);
		}
	}

	//Try yanking these and just use the location the weapon fire is going to.
	// With the extent radius, like I originally did.
	// -fs
	//long lineOfSightNodes[20];
	//long numNodes = target->getLineOfSightNodes(cellPositionRow, cellPositionCol, lineOfSightNodes);
//	for (long i = 0; i < numNodes; i++)
//	{
//		if (land->IsGameSelectTerrainPosition(getLOSPosition()))
//		{
			float elev = TerrainRuntime::groundElevation(getLOSPosition());
			float localStart = getLOSPosition().z - elev;

			glm::vec3 targetPosition = target->getLOSPosition();
		
			if (Team::lineOfSight(getLOSPosition(), target->getLOSPosition(), getTeamId(), target->getAppearRadius(), startExtRad))
			{
				return(true);
			}
//		}
//	}

	return(false);
}
