#include "mc2_czstring.h"
#include "save_archive.h"
#include "content_error.h"
#include "mission_input_guard.h"
#include <string>
#include "combat_clock_archive.h"
#include "save_exactness.h"
#include "appearance_rng.h"
#include "sim_rng_state.h"
// GameObjectManager: what builds the map's objects at mission start (counting, loading, static prop registration, shadow casters) and the load-time prewarms.
// Declared in the class headers; shared names in objmgr_internal.h.
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include <memory>
#include <span>
#include <map>
#include "objmgr_internal.h"
#include "mech3d.h"
#include "gvactor.h"
#include "static_prop_prewarm.h"
#include "terrain_dirty_queue.h"
#include "saved_objects_check.h"
#include "object_slot_codec.h"
#include "watch_list_save_data.h"
#include "mission_codec.h"
#include "mc2fmt.h"
#include "../RenderCore/TreeCanopy.h"
#include "Gates/ground_looks.h"
#include "veg_dumps.h"
#include "../mclib/fast_hash.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/static_caster_set.h"
#include "../GameOS/gameos/load_scope.h"
#include "../GameOS/gameos/gos_render.h"
#include "../GameOS/gameos/gos_mech_batcher.h"
#include "../GameOS/gameos/gos_terrain_lod_chunk.h"
#include "../GameOS/gameos/terrain_cliff_dense_mesh.h"

extern "C" void mission_load_pump();

void assignNearestPowerSupply(GameObjectPtr object, std::span<BuildingPtr> generators) {
    glm::vec3 delta = object->getPosition() - generators[0]->getPosition();
    long nearest = 0;
    float distance = glm::length(delta);
    for (long j = 1; j < static_cast<long>(generators.size()); ++j) {
        delta = object->getPosition() - generators[j]->getPosition();
        const float candidate = glm::length(delta);
        if (candidate < distance) {
            nearest = j;
            distance = candidate;
        }
    }
    object->setPowerSupply(generators[nearest]);
}

void GameObjectManager::countTerrainObjects (PacketFile* terrainFile, long firstHandle)
{
	int packet = terrainFile->getCurrentPacket();
	int size = terrainFile->getPacketSize();
	auto pBuffer = std::make_unique_for_overwrite<unsigned char[]>(size);

#ifdef _DEBUG
	int bytesRead =
#endif
		terrainFile->readPacket( packet, pBuffer.get() );
	gosASSERT( bytesRead == size );

	const auto records = std::as_bytes(std::span(pBuffer.get(), static_cast<std::size_t>(size)));
	const auto count = mc2::mission::objectCount(records);
	if (!count) {
		STOP(("Invalid mission object packet count/size"));
		return;
	}
	totalObjCount = *count;

	if (totalObjCount)
	{
		objData = static_cast<ObjDataLoader *>(std::malloc(sizeof(ObjDataLoader) * totalObjCount));
		memset(objData,0,sizeof(ObjDataLoader) * totalObjCount);
	}
	else
	{
		objData = nullptr;
	}

	ObjDataLoader *data = objData;
	for ( int i = 0; i < totalObjCount; ++i )
	{
		const auto record = mc2::mission::objectRecord(records, i);
		data->objTypeNum = record.type;
		data->vector = glm::vec3(record.position[0], record.position[1], record.position[2]);
		data->rotation = record.rotation;
		data->damage = record.damage;
		data->teamId = record.team;
		data->parentId = record.parentId;

		// convert to block and vertex
		int tileCol{}, tileRow{};

		land->worldToTile( data->vector, tileRow, tileCol );

		const auto block = mc2::mission_input::objectBlock(tileRow, tileCol, Terrain::realVerticesMapSide, land->blocksMapSide);
		if (!block.inside || data->vector.x != data->vector.x || data->vector.y != data->vector.y)
			mc2::content::error(mc2::content::Kind::MissionData, std::to_string(i).c_str(), "placed object outside the map; moved to the edge block");
		data->blockNumber = block.block;
		data->vertexNumber = block.vertex;
		countObject(data);

		data++;
	}

	// fix up handles
	long curHandle = firstHandle;
	for (int i = 0; i < Terrain::numObjBlocks; ++i )
	{
		Terrain::objBlockInfo[i].firstHandle = curHandle;
		curHandle += Terrain::objBlockInfo[i].numObjects;
	}
}

void GameObjectManager::countObject( ObjDataLoader *data)
{
	ObjectTypePtr objType = objTypeManager->get(data->objTypeNum);
	if (!objType)
		objType = objTypeManager->load(data->objTypeNum);

	if (!objType) {
		mc2::content::error(mc2::content::Kind::ObjectType, std::to_string(data->objTypeNum).c_str(), "placed object type missing; skipped");
		return;
	}
	// A stub for a type past the end of object2.pak is a mover class: no handle is reserved, as addObject creates none.
	if (!mc2_saved_objects::isPlacedClass(objType->getObjectClass())) {
		mc2::content::error(mc2::content::Kind::ObjectType, std::to_string(data->objTypeNum).c_str(), "placed object is not a terrain class; skipped");
		return;
	}
			//Fatal(objDataBlock[i].objTypeNum, " GameObjectManager.countTerrainObjects: bad objType ");
		switch (objType->getObjectClass())
		{
			case TERRAINOBJECT:
			case TREE:
				Terrain::objBlockInfo[data->blockNumber].numCollidableObjects++;
				numTerrainObjects++;
				break;
			case TURRET:
				Terrain::objBlockInfo[data->blockNumber].numCollidableObjects++;
				numTurrets++;
				break;
			case GATE:
				Terrain::objBlockInfo[data->blockNumber].numCollidableObjects++;
				numGates++;
				break;
			case KLIEG_LIGHT:
				// Klieg lights are placed terrain objects loaded as BuildingType.
				// Count as buildings but skip the BuildingTypePtr sensor checks.
				numBuildings++;
				break;
			case BUILDING:
			case TREEBUILDING:
			if ((((static_cast<BuildingTypePtr>(objType))->perimeterAlarmRange > 0.0f) &&
				((static_cast<BuildingTypePtr>(objType))->perimeterAlarmTimer > 0.0f)) ||
				((static_cast<BuildingTypePtr>(objType))->lookoutTowerRange > 0.0f) ||
				((static_cast<BuildingTypePtr>(objType))->sensorRange > 0.0f))
				{
					Terrain::objBlockInfo[data->blockNumber].numCollidableObjects++;
				}
				numBuildings++;
				break;
			case BRIDGE:
				numTerrainObjects++;
				break;
			default:
				Fatal(objType->getObjectClass(), " GameObjectManager.countTerrainObjects: bad object type ");
		}
		Terrain::objBlockInfo[data->blockNumber].numObjects++;
}

//---------------------------------------------------------------------------

void GameObjectManager::loadTerrainObjects (PacketFile* terrainFile,
											volatile float& progress, float progressRange )
{
	ZoneScopedN("GameObjectManager::loadTerrainObjects"); MC2_LOAD_SCOPE("GameObjectManager::loadTerrainObjects");
	long curTerrainObjectIndex = 0;
	long curBuildingIndex = 0;
	long curTurretIndex = 0;
	long curGateIndex = 0;

	//------------------------------------------------------------------
	auto handles = std::make_unique_for_overwrite<long[]>(2 * Terrain::numObjBlocks);

	for ( int i = 0; i < Terrain::numObjBlocks; ++i )
	{
		handles[2 * i] = Terrain::objBlockInfo[i].firstHandle;
		handles[(2 * i) + 1] = Terrain::objBlockInfo[i].firstHandle + Terrain::objBlockInfo[i].numCollidableObjects;
	}

	ObjDataLoader *data = objData;

	float increment = 0.0f;
	if (totalObjCount)
		increment = progressRange/totalObjCount;
	{
		ZoneScopedN("GameObjectManager::loadTerrainObjects addObjectLoop"); MC2_LOAD_SCOPE("GameObjectManager::loadTerrainObjects addObjectLoop");
		const bool laps = mc2_diag::tagRequested("LOAD_LAPS");
		struct TypeLap { long objects = 0, misses = 0; double ms = 0, firstMs = 0; };
		std::map<long, TypeLap> byType;
		for (int i = 0; i < totalObjCount; ++i )
		{
			mission_load_pump();
			// Count actual cache misses separately: countObject normally loaded these types already.
			const bool miss = laps && !objTypeManager->get(data->objTypeNum, false);
			const auto start = laps ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
			{ static auto* first = mc2::load::entry("sim.addObject.first");
			  static auto* rest = mc2::load::entry("sim.addObject.rest");
			  mc2::load::Scope objectScope(byType[data->objTypeNum].objects ? rest : first);
			addObject( data,
				curTerrainObjectIndex, curBuildingIndex,
				curTurretIndex, curGateIndex, handles[2 * data->blockNumber],
				handles[(2 * data->blockNumber) + 1]
				);
			}
			auto& lap = byType[data->objTypeNum];
			if (laps) {
				const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
				if (!lap.objects) lap.firstMs = ms;
				lap.misses += miss;
				lap.ms += ms;
			}
			++lap.objects;

			data++;
			progress += increment;
		}
		if (mc2_diag::tagRequested("LOAD_LAPS"))
		for (const auto& [type, lap] : byType)
			mc2::fmt::print_err("[LOAD_LAPS v1] stage=addObject type={} objects={} type_cache_misses={} active_ms={:.3f} first_ms={:.3f}\n",
				type, lap.objects, lap.misses, lap.ms, lap.firstMs);
	}

	handles.reset();

	//Done loading the objects, free the memory holding them!!
	std::free(objData);
	objData = nullptr;

	// Tree placements drive the terrain forest-floor layer (a canopy-density mask is splatted from them in the renderer).
	{
		std::vector<float> treeXY;
		for (long i = 0; i < numTerrainObjects; ++i) {
			TerrainObjectPtr obj = terrainObjects[i];
			if (!obj || obj->getSubType() != TERROBJ_TREE) continue;
			const glm::vec3 p = obj->getPosition();
			treeXY.push_back(p.x); treeXY.push_back(p.y);
		}
		gos_TerrainLodChunk_UploadTreePositions(treeXY);
	}

	//---------------------------------------------------
	// Finally, let's build the control building lists...
	{ ZoneScopedN("GameObjectManager::loadTerrainObjects turretLinks"); MC2_LOAD_SCOPE("GameObjectManager::loadTerrainObjects turretLinks");
	for (int i = 0; i < numTurrets; i++)
	{
		if (mc2::mission::parentCell(turrets[i]->parentId).has_value())
		{
			// A mover can stand on the cell of a destroyed control building: only a real building takes the list id.
			GameObjectPtr cellObject = ObjectManager->findByCellPosition((turrets[i]->parentId>>16),(turrets[i]->parentId & 0x0000ffff));
			BuildingPtr controlBuilding = (cellObject && cellObject->getObjectClass() == BUILDING) ? static_cast<BuildingPtr>(cellObject) : nullptr;
			if (controlBuilding && !controlBuilding->getFlag(OBJECT_FLAG_CONTROLBUILDING) && numTurretControls < MAX_TURRET_CONTROLS)
			{
				controlBuilding->setFlag(OBJECT_FLAG_CAPTURABLE, true);
				controlBuilding->setFlag(OBJECT_FLAG_CONTROLBUILDING, true);
				controlBuilding->listID = numTurretControls;
				turretControls[numTurretControls++] = controlBuilding;
			}
			else if (!cellObject)
			{
				glm::vec3 worldPos;
				if (land)
					land->cellToWorld((turrets[i]->parentId>>16),(turrets[i]->parentId & 0x0000ffff),worldPos);
				PAUSE(("Turret linked to bldg @ R %d, C %d  X:%f Y:%f No Bldg there!",(turrets[i]->parentId>>16),(turrets[i]->parentId & 0x0000ffff),worldPos.x,worldPos.y));
				turrets[i]->parentId = 0xffffffff;
			}
		}
	}
	}

	{ ZoneScopedN("GameObjectManager::loadTerrainObjects gateLinks"); MC2_LOAD_SCOPE("GameObjectManager::loadTerrainObjects gateLinks");
	for (int i = 0; i < numGates; i++)
	{
		if (mc2::mission::parentCell(gates[i]->parentId).has_value())
		{
			GameObjectPtr cellObject = ObjectManager->findByCellPosition((gates[i]->parentId>>16),(gates[i]->parentId & 0x0000ffff));
			BuildingPtr controlBuilding = (cellObject && cellObject->getObjectClass() == BUILDING) ? static_cast<BuildingPtr>(cellObject) : nullptr;
			if (controlBuilding && !controlBuilding->getFlag(OBJECT_FLAG_CONTROLBUILDING) &&
				mc2_saved_objects::canAppendGateControl(numGateControls, MAX_GATE_CONTROLS))
			{
				controlBuilding->setFlag(OBJECT_FLAG_CONTROLBUILDING, true);
				controlBuilding->listID = numGateControls;
				gateControls[numGateControls++] = controlBuilding;
			}
			else if (controlBuilding && !controlBuilding->getFlag(OBJECT_FLAG_CONTROLBUILDING))
				std::fprintf(stderr, "[OBJ_LIST v1] list=gateControls full=%d, building skipped\n", MAX_GATE_CONTROLS);
			else if (!cellObject)
	   		{
	   			PAUSE(("Gate tried to link to building at Row %d, Col %d.  No Bldg there!",(gates[i]->parentId>>16),(gates[i]->parentId & 0x0000ffff)));
				gates[i]->parentId = 0xffffffff;
	   		}
		}
	}
	}

	//-----------------------------------------------------------------------------------
	// Create list of special buildings.  These buildings will be updated at least once
	// every frame regardless of where they are on the terrain and what is visible.
	// This is because perimeter alarms and lookout buildings and ????? must work even
	// if the player is NOT looking at them!!
	{ ZoneScopedN("GameObjectManager::loadTerrainObjects specialBuildings"); MC2_LOAD_SCOPE("GameObjectManager::loadTerrainObjects specialBuildings");
	for (long i = 0; i < numBuildings; i++)
	{
		if (buildings[i]->isSpecialBuilding())
		{
			if (mc2_saved_objects::listHasRoom(numSpecialBuildings, MAX_SPECIAL_BUILDINGS))
				specialBuildings[numSpecialBuildings++] = buildings[i];
			else
				std::fprintf(stderr, "[OBJ_LIST v1] list=specialBuildings full=%d, building skipped\n", MAX_SPECIAL_BUILDINGS);
		}
	}
	}

 	//--------------------------------------------------------------------
	//Now, lets point every lit building to at least one power generator.
	{ ZoneScopedN("GameObjectManager::loadTerrainObjects powerGenerators"); MC2_LOAD_SCOPE("GameObjectManager::loadTerrainObjects powerGenerators");
	for (long i = 0; i < numBuildings; i++)
	{
		if (buildings[i]->isPowerSource())
		{
			if (mc2_saved_objects::listHasRoom(numPowerGenerators, MAX_POWER_GENERATORS))
				powerGenerators[numPowerGenerators++] = buildings[i];
			else
				std::fprintf(stderr, "[OBJ_LIST v1] list=powerGenerators full=%d, building skipped\n", MAX_POWER_GENERATORS);
		}
	}
	}

	if (numPowerGenerators)
	{
		for (int i=0;i<numBuildings;i++)
		{
			assignNearestPowerSupply(buildings[i], std::span(powerGenerators, numPowerGenerators));
		}

		for (int i=0;i<numTerrainObjects;i++)
		{
			assignNearestPowerSupply(terrainObjects[i], std::span(powerGenerators, numPowerGenerators));
		}
	}
}

//---------------------------------------------------------------------------
void GameObjectManager::primeTerrainObjectsForMissionLoad (volatile float& progress, float progressRange)
{
	ZoneScopedN("GameObjectManager::primeTerrainObjectsForMissionLoad"); MC2_LOAD_SCOPE("GameObjectManager::primeTerrainObjectsForMissionLoad");
	if (numTerrainObjects <= 0)
		return;

	long warmedAppearances = 0;
	const float increment = progressRange / static_cast<float>(numTerrainObjects);
	for (long i = 0; i < numTerrainObjects; ++i)
	{
		mission_load_pump();
		TerrainObjectPtr obj = terrainObjects[i];
		if (obj && obj->getExists())
		{
			obj->primeAppearanceForMissionLoad();
			++warmedAppearances;
			// A wall/bridge-class terrain object also renders through BldgAppearance (same rubble-texture first use).
			auto* appearance = obj->getAppearance();
			if (appearance && appearance->getAppearanceClass() == BUILDING_APPR_TYPE)
				static_cast<BldgAppearance*>(appearance)->warmDestroyedTextures();
		}

		progress += increment;
	}

	// First kill of a building type loaded its rubble textures inside the presentation walk (6-25 ms hitch).
	for (long i = 0; i < numBuildings; ++i)
	{
		auto* appearance = buildings[i] && buildings[i]->getExists() ? buildings[i]->getAppearance() : nullptr;
		if (appearance && appearance->getAppearanceClass() == BUILDING_APPR_TYPE)
			static_cast<BldgAppearance*>(appearance)->warmDestroyedTextures();
	}

	TracyPlot("Terrain object appearances warmed during mission load", static_cast<int64_t>(warmedAppearances));
}

// Register static props before geometry finalization so they are visible on the first frame.
// MC2_STATIC_PROP_MISSION_LOAD_REG defaults on; disabling it leaves first-render registration.
void GameObjectManager::registerStaticPropsForMissionLoad() {
	ZoneScopedN("GameObjectManager::registerStaticPropsForMissionLoad"); MC2_LOAD_SCOPE("GameObjectManager::registerStaticPropsForMissionLoad");
	// Forest litter (GroundRockLook bit 32768, drawing only): needles under pines and firs, leaves under the other trees, nothing under
	// palms and dead trees. Here because both a mission start and a saved game come through.
	if (mc2::options::loadForestLayers()) {
		std::vector<float> all, leaf, needle;
		for (long i = 0; i < numTerrainObjects; ++i) {
			TerrainObjectPtr obj = terrainObjects[i];
			if (!obj || obj->getSubType() != TERROBJ_TREE) continue;
			const glm::vec3 p = obj->getPosition();
			all.insert(all.end(), {p.x, p.y});
			auto* tree = dynamic_cast<TreeAppearance*>(obj->getAppearance());
			if (!tree || !tree->appearType || !tree->appearType->name) continue;
			std::string name = tree->appearType->name;
			if (const auto slash = name.find_last_of("/\\"); slash != name.npos) name.erase(0, slash + 1);
			name = name.substr(0, name.find('.'));
			for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			if (const char* standIn = mc2::canopy::standIn(name, mc2::canopy::currentMission)) name = standIn;
			if (name.contains("palm") || name.contains("dead")) continue;
			auto& kind = name.contains("pine") || name.contains("fir") || name.contains("spruce") || name.contains("redwood") ? needle : leaf;
			kind.insert(kind.end(), {p.x, p.y});
		}
		std::fprintf(stderr, "[FOREST_FLOOR v1] trees=%zu leaf=%zu needle=%zu\n", all.size() / 2, leaf.size() / 2, needle.size() / 2);
		gos_TerrainLodChunk_UploadTreePositions(all, leaf, needle);
	}
	// Cliff relief keep-out (render only): the cells with something to stand on take no relief. Read once per map load (a tree that falls later
	// causes no jump); the move map, terrain and overlays are all in place here, and the overlays are purged at the first mission update.
	if (land && Terrain::mapData && Terrain::realVerticesMapSide > 1) {
		const int quads = static_cast<int>(Terrain::realVerticesMapSide) - 1, side = quads * 4;
		std::vector<uint8_t> keep(static_cast<size_t>(side) * side, 0);
		const auto tileOf = [&](GameObjectPtr obj, int& r, int& c) {
			if (!obj) return false;
			const glm::vec3 p = obj->getPosition();
			land->worldToTile(p, r, c);
			return r >= 0 && c >= 0 && r < quads && c < quads;
		};
		for (long i = 0; i < numTerrainObjects; ++i) {
			TerrainObjectPtr obj = terrainObjects[i];
			int r, c;
			if (!tileOf(obj, r, c)) continue;
			if (obj->getSubType() == TERROBJ_TREE) {
				const glm::vec3 p = obj->getPosition();
				mc2terrain::keepOutTree(keep, side, p.x - land->mapTopLeft3d.x, land->mapTopLeft3d.y - p.y, 2);
			} else mc2terrain::keepOutQuad(keep, side, c, r, 2);
		}
		for (long i = 0; i < numBuildings; ++i) { int r, c; if (tileOf(buildings[i], r, c)) mc2terrain::keepOutQuad(keep, side, c, r, 2); }
		for (long i = 0; i < numTurrets; ++i) { int r, c; if (tileOf(turrets[i], r, c)) mc2terrain::keepOutQuad(keep, side, c, r, 2); }
		for (long i = 0; i < numGates; ++i) { int r, c; if (tileOf(gates[i], r, c)) mc2terrain::keepOutQuad(keep, side, c, r, 2); }
		for (int r = 0; r < quads; ++r)
			for (int c = 0; c < quads; ++c) {
				Overlays type = INVALID_OVERLAY;
				DWORD offset = 0;
				land->getOverlay(r, c, type, offset);
				bool block = type != INVALID_OVERLAY;
				// Cement is a texture, not an overlay.
				if (!block && Terrain::terrainTextures) block = Terrain::terrainTextures->isCement(Terrain::mapData->getTexture(r, c) & 0xFFFF);
				if (block) mc2terrain::keepOutQuad(keep, side, c, r, 4);
				// Walkable ground: the whole quad.
				for (int k = 0; GameMap && k < 9; ++k) {
					const long row = r * 3 + k / 3, col = c * 3 + k % 3;
					if (GameMap->getPassable(row, col) || GameMap->getWall(row, col) || GameMap->getGate(row, col)) { mc2terrain::keepOutQuad(keep, side, c, r, 8); break; }
				}
			}
		gos_TerrainLodChunk_UploadReliefKeepOut(keep, side);
	}
	if (!GpuStaticPropRegistry::isMissionLoadRegEnabled()) return;
	const bool laps = mc2_diag::tagRequested("LOAD_LAPS");
	const auto lapStart = std::chrono::steady_clock::now();   // also feeds the default LOAD_TRACE event
	auto arrayStart = lapStart;
	double arrayMs[4]{};

	int totalEnumerated = 0, totalRegistered = 0, totalSkipped = 0;
	// Per-array counts distinguish missing appearances from failed registrations.
	int byArr_enum[4] = {0,0,0,0}; // 0=terrainObjects 1=buildings 2=turrets 3=gates
	int byArr_reg[4]  = {0,0,0,0};
	int byArr_skip[4] = {0,0,0,0};
	int byArr_noapp[4]= {0,0,0,0};
	int currentArr = 0;

	// Appearance state must match the object before registration to avoid props at world origin
	// and incorrect selection or allegiance after a restore.
	auto registerOne = [&](GameObjectPtr obj) {
		if (!obj) return;
		++totalEnumerated;
		++byArr_enum[currentArr];
		AppearancePtr app = obj->getAppearance();
		if (!app) { ++totalSkipped; ++byArr_skip[currentArr]; ++byArr_noapp[currentArr]; return; }
		const long teamId = obj->getTeamId();
		const long homeRelation = Team::home ? Team::getRelation(teamId, Team::home->getId()) : 0;
		app->setObjectParameters(obj->getPosition(), obj->getRotation(), obj->drawFlags, teamId, homeRelation);
		// Load-time setters already fed this pose to the recipe built below.
		app->terrainPoseDirty = false;
		app->registerStatic();
		if (app->isStaticRegistered()) { ++totalRegistered; ++byArr_reg[currentArr]; }
		else                           { ++totalSkipped;    ++byArr_skip[currentArr]; }
	};

	currentArr = 0;
	{ ZoneScopedN("StaticPropRegistration terrainObjects"); MC2_LOAD_SCOPE("StaticPropRegistration terrainObjects");
	for (long i = 0; i < numTerrainObjects; ++i)
		registerOne(terrainObjects[i]);
	}
	if (laps) arrayMs[0] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - arrayStart).count();
	arrayStart = laps ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
	currentArr = 1;
	{ ZoneScopedN("StaticPropRegistration buildings"); MC2_LOAD_SCOPE("StaticPropRegistration buildings");
	for (long i = 0; i < numBuildings; ++i)
		registerOne(buildings[i]);
	}
	if (laps) arrayMs[1] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - arrayStart).count();
	arrayStart = laps ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
	currentArr = 2;
	{ ZoneScopedN("StaticPropRegistration turrets"); MC2_LOAD_SCOPE("StaticPropRegistration turrets");
	for (long i = 0; i < numTurrets; ++i)
		registerOne(turrets[i]);
	}
	if (laps) arrayMs[2] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - arrayStart).count();
	arrayStart = laps ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
	currentArr = 3;
	{ ZoneScopedN("StaticPropRegistration gates"); MC2_LOAD_SCOPE("StaticPropRegistration gates");
	for (long i = 0; i < numGates; ++i)
		registerOne(gates[i]);
	}
	if (mc2_diag::tagEnabled("LOAD_TRACE")) {
		char json[200];
		mc2::fmt::to_buf(json, "{{\"stage\":\"static_prop_registration\",\"total_ms\":{:.3f}}}",
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - lapStart).count());
		mc2_diag::writeEvent("LOAD_TRACE", 1, 0, json);
	}
	if (mc2_diag::tagRequested("LOAD_LAPS")) {
		arrayMs[3] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - arrayStart).count();
		mc2::fmt::print_err("[LOAD_LAPS v1] stage=static_prop_registration total_ms={:.3f} terrainObjects_ms={:.3f} buildings_ms={:.3f} turrets_ms={:.3f} gates_ms={:.3f}\n",
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - lapStart).count(), arrayMs[0], arrayMs[1], arrayMs[2], arrayMs[3]);
	}

	MC2_DIAGFE(stderr,
		"[STATIC_PROP_REG v1] event=mission_load enumerated=%d registered=%d skipped=%d\n",
		totalEnumerated, totalRegistered, totalSkipped);
	MC2_DIAGFE(stderr,
		"[STATIC_PROP_REG v1] event=mission_load_byarr "
		"terrainObjects=%d/%d (skip=%d noapp=%d) "
		"buildings=%d/%d (skip=%d noapp=%d) "
		"turrets=%d/%d (skip=%d noapp=%d) "
		"gates=%d/%d (skip=%d noapp=%d)\n",
		byArr_reg[0], byArr_enum[0], byArr_skip[0], byArr_noapp[0],
		byArr_reg[1], byArr_enum[1], byArr_skip[1], byArr_noapp[1],
		byArr_reg[2], byArr_enum[2], byArr_skip[2], byArr_noapp[2],
		byArr_reg[3], byArr_enum[3], byArr_skip[3], byArr_noapp[3]);
	fflush(stderr);
}

void GameObjectManager::buildStaticShadowCasterSet() {
	ZoneScopedN("GameObjectManager::buildStaticShadowCasterSet"); MC2_LOAD_SCOPE("GameObjectManager::buildStaticShadowCasterSet");
	mc2shadow::StaticCasterSet& set = mc2shadow::staticCasterSet();
	static_assert(TREE == mc2shadow::kObjectClassTree && TREEBUILDING == mc2shadow::kObjectClassTreeBuilding);   // caster categories (static_caster_set.h)
	set.beginRebuild();
	auto addAll = [&set](auto objects, mc2shadow::CasterKind kind) {
		for (GameObjectPtr obj : objects) {
			if (!obj || !obj->getExists()) continue;
			AppearancePtr app = obj->getAppearance();
			if (!app) continue;
			const int32_t recipe = app->getShadowCasterRecipeIndex();
			if (recipe < 0 && kind != mc2shadow::CasterKind::Turret) continue;
			mc2shadow::StaticCasterEntry e;
			e.owner = app;
			e.gameHandle = static_cast<uint32_t>(obj->getHandle());
			e.recipeIndex = recipe;
			e.kind = kind;
			e.damageState = obj->isDestroyed() ? 1 : 0;
			e.objectClass = obj->getObjectClass();
			set.add(e);
		}
	};
	addAll(std::span(terrainObjects, static_cast<size_t>(numTerrainObjects)), mc2shadow::CasterKind::TerrainObject);
	addAll(std::span(buildings, static_cast<size_t>(numBuildings)), mc2shadow::CasterKind::Building);
	addAll(std::span(turrets, static_cast<size_t>(numTurrets)), mc2shadow::CasterKind::Turret);
	addAll(std::span(gates, static_cast<size_t>(numGates)), mc2shadow::CasterKind::Gate);
	set.endRebuild();
}

// STATIC-REG-PREWARM-QUEUE-1: mission-load off-screen light bake.
// Must be called AFTER finalizeGeometry() and AFTER eye->init() so that
// world lights are valid (Camera::getWorldLights()/getNumLights() return live data).
// Walks the same four object arrays as registerStaticPropsForMissionLoad().
// For each registered-and-latched static prop, calls
//   app->prewarmStaticLightBake(cam)
// which runs SetLightList → TransformMultiShape_HierarchyOnly → mc2CacheOrBakeStaticGpuLight
// and clears needsFullBakeNextFrame if the bake produced a valid permanent SSBO slot.
// Guarded by MC2_STATIC_REG_PREWARM=1 (default off).
void prewarmStaticPropLightBakes(GameObjectManager& objects, Camera* cam)
{
	ZoneScopedN("GameObjectManager::prewarmStaticPropLightBakes"); MC2_LOAD_SCOPE("GameObjectManager::prewarmStaticPropLightBakes");
	static const bool s_enabled  = true;   // ships ON (presentation-terrain 2026-11-05): offscreen registered props otherwise never leave needsFullBakeNextFrame and take the full update() every frame
	static const bool s_trace    = false;
	if (!s_enabled) return;

	auto t0 = std::chrono::steady_clock::now();

	int attempted = 0, baked = 0;
	int skipped_no_lights = 0, skipped_not_registered = 0;
	int skipped_no_multishape = 0, failed_no_cached_index = 0;

	auto tryBake = [&](GameObjectPtr obj) {
		if (!obj) return;
		AppearancePtr app = obj->getAppearance();
		if (!app) { ++skipped_no_multishape; return; }
		if (!app->isStaticRegistered()) { ++skipped_not_registered; return; }
		if (!app->needsPrewarmBake()) return;  // already baked or not latched
		if (!cam || cam->getNumLights() == 0) { ++skipped_no_lights; return; }
		++attempted;
		if (s_trace) {
			mc2::fmt::print_err("STATIC_REG_PREWARM_TRACE: obj={:016X} recipeIdx={:d}\n",
				mc2::fmt::as_ptr(static_cast<void*>(obj)), mc2::fmt::as_i32(app->getStaticRecipeIndex()));
		}
		graphics::pump_loading_events();   // one bake per object; the meter must not freeze across a few thousand
		if (app->prewarmStaticLightBake(cam)) {
			++baked;
		} else {
			++failed_no_cached_index;
		}
	};

	for (long i = 0; i < objects.numTerrainObjects; ++i) tryBake(objects.terrainObjects[i]);
	for (long i = 0; i < objects.numBuildings;      ++i) tryBake(objects.buildings[i]);
	for (long i = 0; i < objects.numTurrets;        ++i) tryBake(objects.turrets[i]);
	for (long i = 0; i < objects.numGates;          ++i) tryBake(objects.gates[i]);

	// Count remaining needsPrewarmBake objects (acceptance metric).
	int remaining_needs_full_bake = 0;
	auto countRemaining = [&](GameObjectPtr obj) {
		if (!obj) return;
		AppearancePtr app = obj->getAppearance();
		if (app && app->needsPrewarmBake()) ++remaining_needs_full_bake;
	};
	for (long i = 0; i < objects.numTerrainObjects; ++i) countRemaining(objects.terrainObjects[i]);
	for (long i = 0; i < objects.numBuildings;      ++i) countRemaining(objects.buildings[i]);
	for (long i = 0; i < objects.numTurrets;        ++i) countRemaining(objects.turrets[i]);
	for (long i = 0; i < objects.numGates;          ++i) countRemaining(objects.gates[i]);

	auto t1 = std::chrono::steady_clock::now();
	long long elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

	mc2::fmt::print_out("STATIC_REG_PREWARM: enabled=1 attempted={:d} baked={:d} skipped_no_lights={:d} skipped_not_registered={:d} skipped_no_multishape={:d} failed_no_cached_index={:d} remaining_needs_full_bake={:d} elapsed_us={:d}\n",
	       mc2::fmt::as_i32(attempted), mc2::fmt::as_i32(baked),
	       mc2::fmt::as_i32(skipped_no_lights), mc2::fmt::as_i32(skipped_not_registered),
	       mc2::fmt::as_i32(skipped_no_multishape), mc2::fmt::as_i32(failed_no_cached_index),
	       mc2::fmt::as_i32(remaining_needs_full_bake), mc2::fmt::as_i64(elapsed_us));
	fflush(stdout);
}

// Mission load: the first GPU mech flush uploads every mover's paint/AO/normal textures inside the first drawn frame
// (110-256 ms on mc2_01/mc2_24). Realize them behind the loading screen; the lazy path stays as the fallback.
void prewarmMoverGpuTextures(GameObjectManager& objects)
{
	ZoneScopedN("GameObjectManager::prewarmMoverGpuTextures"); MC2_LOAD_SCOPE("GameObjectManager::prewarmMoverGpuTextures");
	// Stop when GPU headroom is short: the rest upload lazily with the first flush, in-view content first.
	// Two passes: the player's own movers first, so a tripped guard never spends the headroom on undrawn enemies.
	long done = 0;
	for (int pass = 0; pass < 2; ++pass) {
		const auto wanted = [pass](GameObject* o) { return (Team::home && o->getTeamId() == Team::home->getId()) == (pass == 0); };
		for (long i = 0; objects.mechs && i < objects.numMechs && gpuMechPrewarmHasRoom(); ++i)
			if (objects.mechs[i] && objects.mechs[i]->getExists() && wanted(objects.mechs[i]))
				if (auto* app = dynamic_cast<Mech3DAppearance*>(objects.mechs[i]->getAppearance())) { app->prewarmGpuTextures(); ++done; graphics::pump_loading_events(); }
		for (long i = 0; objects.vehicles && i < objects.numVehicles && gpuMechPrewarmHasRoom(); ++i)
			if (objects.vehicles[i] && objects.vehicles[i]->getExists() && wanted(objects.vehicles[i]))
				if (auto* app = dynamic_cast<GVAppearance*>(objects.vehicles[i]->getAppearance())) { app->prewarmGpuTextures(); ++done; graphics::pump_loading_events(); }
	}
	if (mc2_diag::tagRequested("MECH_PREWARM")) std::fprintf(stderr, "[MECH_PREWARM v1] prewarmed=%ld of mechs=%ld vehicles=%ld\n", done, objects.numMechs, objects.numVehicles);
}

// [TREE_BOUNDS v1]: per tree the sim radius (stock shape) beside the render shape's own bounds and the pre-pin radius, so the
// Classic and Remastered runs diff byte-equal in the sim column. [TREE_LOS v1]: LOS from the first movers to a stride of trees
// using the sim radius and the pre-pin radius; the first hash must not change with the option, the second shows the probe sees the old leak.
void mc2EmitTreeBoundsDump(std::string_view stageView)
{
	const std::string stageText(stageView);
	const char* stage = stageText.c_str();
	const bool bounds = mc2_diag::tagRequested("TREE_BOUNDS"), los = mc2_diag::tagRequested("TREE_LOS"), mark = mc2_diag::tagRequested("TREE_MARK");
	if ((!bounds && !los && !mark) || !ObjectManager) return;
	// [TREE_MARK v1]: the cell data the editor's mission save writes (TreeAppearance::markTerrain: forest flag + LOS height) for every tree,
	// hashed. Must not change with the Trees option or a mod tree record.
	if (mark) {
		const size_t side = static_cast<size_t>(Terrain::realVerticesMapSide) * MAPCELL_DIM;
		std::vector<_ScenarioMapCellInfo> cells(side * side);
		std::memset(cells.data(), 0, cells.size() * sizeof(cells[0]));
		long marked = 0;
		for (long i = 0; i < ObjectManager->getNumTerrainObjects(); ++i) {
			TerrainObjectPtr obj = ObjectManager->getTerrainObject(i);
			auto* ta = obj && obj->getSubType() == TERROBJ_TREE ? dynamic_cast<TreeAppearance*>(obj->getAppearance()) : nullptr;
			if (!ta) continue;
			ta->markTerrain({cells.data(), static_cast<long>(side)}, SPECIAL_FOREST, 0); ++marked;
		}
		std::vector<uint8_t> bytes;
		long forest = 0;
		for (const auto& c : cells) {
			bytes.push_back(c.forest ? 1 : 0);
			const uint32_t h = static_cast<uint32_t>(c.lineOfSight);
			for (int b = 0; b < 4; ++b) bytes.push_back(static_cast<uint8_t>(h >> (8 * b)));
			forest += c.forest;
		}
		// gated by mc2_diag::tagRequested("TREE_MARK") (the bool this block is under)
		std::fprintf(stderr, "[TREE_MARK v1] stage=%s trees=%ld forest_cells=%ld cells_hash=%016llx\n", stage, marked, forest,
			static_cast<unsigned long long>(mc2::content::fastHash(bytes)));
		if (!bounds && !los) return;
	}
	const long movers = std::min<long>(ObjectManager->getNumMovers(), 4);
	std::vector<uint8_t> simBytes, oldBytes;
	long trees = 0, probed = 0, differing = 0;
	for (long i = 0; i < ObjectManager->getNumTerrainObjects(); ++i) {
		TerrainObjectPtr obj = ObjectManager->getTerrainObject(i);
		if (!obj || obj->getSubType() != TERROBJ_TREE) continue;
		auto* ta = dynamic_cast<TreeAppearance*>(obj->getAppearance());
		if (!ta || !ta->appearType) continue;
		++trees;
		const glm::vec3 p = obj->getPosition();
		const auto* stock = ta->appearType->getTreeCollisionShape(0);
		const float simR = ta->getRadius();
		const float renderExt = ta->treeShape ? ta->treeShape->GetExtentRadius() : 0.0f;
		const float renderObb = ta->treeShape
			? mc2::treebounds::obbRadius(glm::vec3(0.0f), ta->treeShape->GetMinBox(), ta->treeShape->GetMaxBox(), ta->treeShape->GetRootNodeCenter(), -1.0f) : 0.0f;
		const float oldR = std::max(renderObb, renderExt);   // what getRadius returned before the stock pin
		const long chain = ta->treeMakerChain ? static_cast<long>(ta->treeMakerChain - ta->appearType->treeMakerChains.data()) : -1;
		if (bounds)
			// gated by mc2_diag::tagRequested("TREE_BOUNDS") (the bool this block is under)
			std::fprintf(stderr, "[TREE_BOUNDS v1] stage=%s h=%ld xy=%.3f,%.3f override=%d chain=%ld sim=%.4f stockExt=%.4f renderExt=%.4f renderObb=%.4f old=%.4f\n",
				stage, static_cast<long>(obj->getHandle()), p.x, p.y, ta->appearType->hasTreeRenderOverride() ? 1 : 0, chain, simR,
				stock ? stock->extentRadius : 0.0f, renderExt, renderObb, oldR);
		if (los && movers > 0 && (trees % 8) == 1 && probed < 1500) {
			++probed;
			for (long m = 0; m < movers; ++m) {
				MoverPtr mv = ObjectManager->getMover(m);
				if (!mv) continue;
				const glm::vec3 from = SensorSystemManager::losPosition(mv), to = obj->getLOSPosition();
				const bool a = Team::lineOfSight(from, to, mv->getTeamId(), simR, 0.0f);
				const bool b = Team::lineOfSight(from, to, mv->getTeamId(), oldR, 0.0f);
				simBytes.push_back(a ? 1 : 0); oldBytes.push_back(b ? 1 : 0);
				differing += a != b;
			}
		}
	}
	if (los)
		// gated by mc2_diag::tagRequested("TREE_LOS") (the bool this block is under)
		std::fprintf(stderr, "[TREE_LOS v1] stage=%s trees=%ld probed=%ld movers=%ld rays=%zu sim_hash=%016llx old_hash=%016llx old_differs=%ld\n",
			stage, trees, probed, movers, simBytes.size(),
			static_cast<unsigned long long>(mc2::content::fastHash(simBytes)), static_cast<unsigned long long>(mc2::content::fastHash(oldBytes)), differing);
}
