#include "mc2_czstring.h"
#include "save_archive.h"
#include "content_error.h"
#include "mission_input_guard.h"
#include <string>
#include "combat_clock_archive.h"
#include "save_exactness.h"
#include "appearance_rng.h"
#include "sim_rng_state.h"
// GameObjectManager: the object CopyTo / CopyFrom / Save / checkSavedObjects / Load and the animation-state save and restore.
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

// Legacy saves dispatch by native size; keep that reader unambiguous.
namespace {
constexpr bool recordSizesDistinct() {
	constexpr size_t sizes[] = { sizeof(TerrainObjectData), sizeof(BuildingData), sizeof(TurretData), sizeof(GateData),
	                             sizeof(ArtilleryData), sizeof(CarnageData), sizeof(MechData), sizeof(GroundVehicleData),
	                             sizeof(WeaponBoltData), sizeof(GameObjectData), sizeof(MoverData) };
	for (size_t i = 0; i < std::size(sizes); ++i)
		for (size_t j = i + 1; j < std::size(sizes); ++j)
			if (sizes[i] == sizes[j])
				return false;
	return true;
}
static_assert(recordSizesDistinct(), "two saved object record types share a size: Load could not tell them apart");
} // namespace


//---------------------------------------------------------------------------
constexpr int MAX_TERRAIN_OBJECTS = 3000;

constexpr int OLD_FILE_SIZE = 2200;

// WATCHID-LOAD-GUARD-1: rate-limited diagnostic for invalid watch data read
// from an untrusted/corrupt/cross-version save. Emits a one-time stderr line
// (visible without any diag tag) plus a rate-limited WATCHID_LOAD JSONL event.
static void mc2_watchidLoadDiag(mc2::czstring what, long a, long b)
{
	static unsigned long s_loadDrops = 0;
	++s_loadDrops;
	if (s_loadDrops == 1)
		mc2::fmt::print_err("[WATCHID_LOAD] invalid watch data on load ({} a={:d} b={:d}); slot invalidated. Further occurrences rate-limited.\n", mc2::fmt::safe(what), mc2::fmt::as_long(a), mc2::fmt::as_long(b));
	if (mc2_diag::tagEnabled("WATCHID_LOAD") &&
		(s_loadDrops == 1 || (s_loadDrops & 0xFF) == 0)) {
		char _wl_buf[160];
		(*std::format_to_n(_wl_buf, (sizeof(_wl_buf)) - 1,
			"{{\"what\":\"{}\",\"a\":{:d},\"b\":{:d},\"drops\":{:d}}}", mc2::fmt::safe(what), mc2::fmt::as_i32(a), mc2::fmt::as_i32(b), mc2::fmt::as_u32(s_loadDrops)).out = '\0');
		mc2_diag::writeEvent("WATCHID_LOAD", 1, 0, _wl_buf);
	}
}

//-------------------------------------------------------------------
void GameObjectManager::CopyTo (ObjectManagerData *data)
{
	data->maxObjects 		= getMaxObjects();
	data->numElementals		= numElementals;
	data->numTerrainObjects = numTerrainObjects;
	data->numBuildings		= numBuildings;
	data->numTurrets		= numTurrets;
	data->numWeapons		= numWeapons;
	data->numCarnage		= numCarnage;
	data->numLights			= numLights;
	data->numArtillery		= numArtillery;
	data->numGates			= numGates;
	data->maxMechs			= maxMechs;
	data->maxVehicles		= maxVehicles;
	data->numMechs			= numMechs;
	data->numVehicles		= numVehicles;
	data->nextWatchId		= nextWatchID;
}

//-------------------------------------------------------------------
void GameObjectManager::CopyFrom (ObjectManagerData *data)
{
	numElementals		=    data->numElementals;
	numTerrainObjects   =    data->numTerrainObjects;
	numBuildings        =    data->numBuildings;
	numTurrets          =    data->numTurrets;
	numWeapons          =    data->numWeapons;
	numCarnage          =    data->numCarnage;
	numLights           =    data->numLights;
	numArtillery        =    data->numArtillery;
	numGates            =    data->numGates;
	maxMechs            =    data->maxMechs;
	maxVehicles         =    data->maxVehicles;
	numMechs            =    data->numMechs;
	numVehicles         =    data->numVehicles;

	// WATCHID-LOAD-GUARD-1: nextWatchId is untrusted on-disk data. getByWatchID()
	// reads watchList[watchID] for watchID < nextWatchID, and watchList is sized
	// getMaxObjects()+1 (allocated in Load right after this), so a corrupt or
	// cross-version nextWatchId would let a later getByWatchID() index out of
	// bounds. Clamp to the allocation. The count fields above are already applied,
	// so getMaxObjects() reflects the loaded scene. Never trust the serialized
	// value blindly (mirrors the Save-side clamp in OBJMGR-WATCHID-BOUNDS-1).
	const long _cap = getMaxObjects() + 1;
	const unsigned long _clampedNext = mc2watch::clampSavedNextWatchId(data->nextWatchId, getMaxObjects());
	if (static_cast<long>(_clampedNext) != data->nextWatchId)
		mc2_watchidLoadDiag("nextWatchId", static_cast<long>(data->nextWatchId), _cap);
	nextWatchID = _clampedNext;
}

//-------------------------------------------------------------------
#include "save_struct_zero.h"
long GameObjectManager::Save (PacketFilePtr file, long packetNum)
{
	mc2::save::SavedWatchList watches;
	watches.indices.resize(getMaxObjects() + 1);
	auto& watchSave = watches.indices;

	MC2_SAVE_STRUCT(ObjectManagerData, data);
	CopyTo(&data);

	auto header = mc2::save::encodeTaggedRecord(data, mc2::save::objectManagerTag);
	file->writePacket(packetNum, header.data(), static_cast<unsigned int>(header.size()), STORAGE_TYPE_RAW);
	packetNum++;

	for (long i=0;i<=getMaxObjects();i++)
	{
		if (objList[i])
		{
			objList[i]->Save(file,packetNum);
			packetNum++;

			//Find the watchID from the watchlist for this object.
			// If none, let it be.  It'll be zero already
			// DO NOT CALL getWatchID!!!!!!!
			// That will assign them to objects which don't have them!!!!
			// OBJMGR-WATCHID-BOUNDS-1: clamp independently of setWatchID —
			// watchList and watchSave are both sized getMaxObjects()+1, so j must
			// not exceed getMaxObjects(). Previously j<=nextWatchID could read
			// watchList[j] / write watchSave[j] one past the allocation
			// (nextWatchID can legitimately equal getMaxObjects()+1).
			const long _watchHi = mc2watch::clampSaveLoopLimit(nextWatchID, getMaxObjects());
			for (long j=0;j<=_watchHi;j++)
			{
				if (watchList[j] == objList[i])
				{
					watchSave[j] = i;
				}
			}
		}
		else
		{
			packetNum++;
		}
	}

	auto bytes = mc2::save::encodeTaggedRecord(watches, mc2::save::watchListTag);
	if (bytes.empty()) Fatal(0, "Invalid watch list on save");
	file->writePacket(packetNum, bytes.data(), static_cast<unsigned int>(bytes.size()), STORAGE_TYPE_ZLIB);
	packetNum++;

	return packetNum;
}

//-------------------------------------------------------------------
// The object type a saved record names, or null (logged) when this build does not know it. A null type
// makes the slot an empty one, the same as a record that never had a type.
ObjectTypePtr GameObjectManager::savedObjectType (long typeNum, long slot)
{
	if (typeNum <= 0)
		return nullptr;
	ObjectTypePtr objType = getObjectType(typeNum);
	if (!objType)
		mc2::fmt::print_err("[SAVE v1] event=object_skipped reason=unknown_object_type slot={:d} type={:d}\n", mc2::fmt::as_i32(slot), mc2::fmt::as_i32(typeNum));
	return objType;
}

//-------------------------------------------------------------------
std::optional<std::string_view> GameObjectManager::checkSavedObjects (PacketFilePtr file, long* headerPacket, bool saveV2, bool managerValues, bool watchValues, bool objectValues)
{
	using namespace mc2_saved_objects;
	RecordSizes sizes = {};
	sizes.byClass[kTerrain] = sizeof(TerrainObjectData);
	sizes.byClass[kBuilding] = sizeof(BuildingData);
	sizes.byClass[kTurret] = sizeof(TurretData);
	sizes.byClass[kGate] = sizeof(GateData);
	sizes.byClass[kArtillery] = sizeof(ArtilleryData);
	sizes.byClass[kCarnage] = sizeof(CarnageData);
	sizes.byClass[kMech] = sizeof(MechData);
	sizes.byClass[kVehicle] = sizeof(GroundVehicleData);
	sizes.byClass[kBolt] = sizeof(WeaponBoltData);
	sizes.pureObject = sizeof(GameObjectData);
	sizes.pureMover = sizeof(MoverData);

	const long resume = file->getCurrentPacket();
	if (!mc2::save::readSavedCombatClock(*file, saveV2))
		return "invalid_combat_clock";
	const long numPackets = file->getNumPackets();
	auto sizeAt = [file](uint32_t packet) -> uint32_t {
		file->seekPacket(static_cast<int>(packet));
		return static_cast<uint32_t>(file->getPacketSize());
	};

	// Tagged headers are identified by their wire tag; legacy headers retain the native-size probe.
	std::optional<std::string_view> verdict = "no_object_manager_header";
	for (long p = 0; p < numPackets; ++p) {
		ObjectManagerData data{};
		const auto size = sizeAt(static_cast<uint32_t>(p));
		if (managerValues) {
			if (size < 8 || size > mc2::save::maxFileBytes) continue;
			mc2::save::Bytes bytes(size);
			if (file->readPacket(static_cast<int>(p), bytes.data()) != size) continue;
			mc2::save::Archive probe(bytes);
			std::uint32_t tag = 0;
			probe(tag);
			if (tag != mc2::save::objectManagerTag) continue;
			if (!mc2::save::decodeTaggedRecord(bytes, data, tag)) {
				verdict = "invalid_object_manager_header";
				break;
			}
		} else {
			if (size != sizeof(data)) continue;
			file->readPacket(static_cast<int>(p), reinterpret_cast<MemoryPtr>(&data));
		}
		HeaderCounts h = {};
		h.byClass[kTerrain] = data.numTerrainObjects;
		h.byClass[kBuilding] = data.numBuildings;
		h.byClass[kTurret] = data.numTurrets;
		h.byClass[kGate] = data.numGates;
		h.byClass[kArtillery] = data.numArtillery;
		h.byClass[kCarnage] = data.numCarnage;
		h.byClass[kMech] = data.maxMechs;
		h.byClass[kVehicle] = data.maxVehicles;
		h.byClass[kBolt] = data.numWeapons;
		h.elementals = data.numElementals;
		h.lights = data.numLights;
		if (!plausibleHeader(h))
			continue;
		if (!moverCountsConsistent(data.numMechs, data.numVehicles, data.maxMechs, data.maxVehicles, MAX_MOVERS)) {
			verdict = "mover_count_mismatch";
			break;
		}
		if (data.maxObjects != slotCount(h)) {
			verdict = "object_capacity_mismatch";
			break;
		}
		auto classAt = [&](std::uint32_t packet, std::uint32_t slot) -> std::optional<int> {
			const auto size = sizeAt(packet);
			if (size < 8 || size > mc2::save::maxFileBytes) return std::nullopt;
			mc2::save::Bytes bytes(size);
			if (file->readPacket(packet, bytes.data()) != size) return std::nullopt;
			const auto c = mc2::save::objectSlotClass(bytes);
			if (!c || !mc2::save::validObjectSlot(bytes, *c, slot)) return std::nullopt;
			return c;
		};
		const auto why = objectValues
			? checkRun(h, sizes, static_cast<uint32_t>(p), static_cast<uint32_t>(numPackets), sizeAt, watchValues, classAt)
			: checkRun(h, sizes, static_cast<uint32_t>(p), static_cast<uint32_t>(numPackets), sizeAt, watchValues);
		if (!why) {
			if (watchValues) {
				const auto packet = static_cast<int>(p + slotCount(h) + 2);
				mc2::save::Bytes bytes(sizeAt(packet));
				mc2::save::SavedWatchList watches;
				if (file->readPacket(packet, bytes.data()) != bytes.size() ||
					!mc2::save::decodeTaggedRecord(bytes, watches, mc2::save::watchListTag) ||
					watches.indices.size() != slotCount(h) + 1) {
					verdict = "bad_watch_table";
					break;
				}
			}
			// Load indexes Terrain::objBlockInfo with blockNumber and keeps vertexNumber as a vertex of a 20 x 20 block.
			// The running mission is the saved one (other_mission is refused earlier), so its block table is the bound.
			auto badPlacement = [](const TerrainObjectData& t) {
				return t.vertexNumber < 0 || t.vertexNumber >= 400 || t.blockNumber < 0 ||
					(Terrain::numObjBlocks > 0 && t.blockNumber >= Terrain::numObjBlocks);
			};
			bool placementBad = false;
			for (long slot = 0; slot <= slotCount(h) && !placementBad; ++slot) {
				const auto packet = static_cast<int>(p + 1 + slot);
				const auto size = sizeAt(static_cast<uint32_t>(packet));
				if (size == 0 || size > mc2::save::maxFileBytes) continue;
				mc2::save::Bytes bytes(size);
				if (file->readPacket(packet, bytes.data()) != size) {
					// Load uses the bytes of a failed legacy read anyway, so a record that cannot be read cannot be vouched for.
					placementBad = true;
					break;
				}
				if (objectValues) {
					const auto c = mc2::save::objectSlotClass(bytes);
					if (!c) continue;
					if (*c == kTerrain) {
						mc2::save::TerrainRecord record;
						placementBad = mc2::save::decodeTaggedRecord(bytes, record, mc2::save::terrainTag) && badPlacement(record.value);
					} else if (*c == kBuilding) {
						mc2::save::BuildingRecord record;
						placementBad = mc2::save::decodeTaggedRecord(bytes, record, mc2::save::buildingTag) && badPlacement(record.value);
					} else if (*c == kTurret) {
						TurretData value{};
						placementBad = mc2::save::decodeObjectSlot<mc2::save::TurretRecord>(bytes, value, kTurret) && badPlacement(value);
					} else if (*c == kGate) {
						GateData value{};
						placementBad = mc2::save::decodeObjectSlot<mc2::save::GateRecord>(bytes, value, kGate) && badPlacement(value);
					}
				} else if (size == sizeof(TerrainObjectData)) {
					placementBad = badPlacement(*reinterpret_cast<const TerrainObjectData*>(bytes.data()));
				} else if (size == sizeof(BuildingData)) {
					placementBad = badPlacement(*reinterpret_cast<const BuildingData*>(bytes.data()));
				} else if (size == sizeof(TurretData)) {
					placementBad = badPlacement(*reinterpret_cast<const TurretData*>(bytes.data()));
				} else if (size == sizeof(GateData)) {
					placementBad = badPlacement(*reinterpret_cast<const GateData*>(bytes.data()));
				}
			}
			if (placementBad) {
				verdict = "invalid_object_placement";
				break;
			}
			if (headerPacket)
				*headerPacket = p;
			verdict = std::nullopt;
			for (long slot = 0; slot <= slotCount(h); ++slot) {
				if (objectValues) break; // All tagged payloads, including bolt deadlines, were checked above.
				const auto packet = static_cast<int>(p + 1 + slot);
				if (sizeAt(packet) != sizeof(WeaponBoltData)) continue;
				WeaponBoltData bolt{};
				if (file->readPacket(packet, reinterpret_cast<MemoryPtr>(&bolt)) != sizeof(bolt) ||
					!mc2::combat::validSavedDeadline(bolt.retireDeadlineTick, bolt.retireDeadlineState)) {
					verdict = "invalid_bolt_deadline";
					break;
				}
			}
			break;
		}
		verdict = why;
	}
	file->seekPacket(static_cast<int>(resume));
	return verdict;
}

//-------------------------------------------------------------------
long GameObjectManager::Load (PacketFilePtr file, long packetNum, bool managerValues, bool watchValues, bool objectValues)
{
	ObjectManagerData data{};
	if (managerValues) {
		file->seekPacket(packetNum);
		if (file->getPacketSize() != 68) Fatal(0, "Invalid object manager packet size");
		mc2::save::Bytes bytes(68);
		if (file->readPacket(packetNum, bytes.data()) != bytes.size() ||
			!mc2::save::decodeTaggedRecord(bytes, data, mc2::save::objectManagerTag))
			Fatal(0, "Invalid object manager value record");
	} else {
		file->readPacket(packetNum,reinterpret_cast<MemoryPtr>(&data));
	}
	packetNum++;

	CopyFrom(&data);

	//------------------------------------------------------------------
	//Create the ObjList and WatchList EXACTLY like we normally do.
	GameObject::setInitialize(true);

	//-----------------------------------------------------------
	// First element in list is NULL (handle of 0 is always NULL)
	invalidateTerrainTickList();
	objList = entities.reset(getMaxObjects() + 1);
	mc2::terrainDirtyQueue().reset(getMaxObjects() + 1);
	staticResident.reset(getMaxObjects() + 1);
	blockWasActive.assign(Terrain::numObjBlocks, 0);
	resetPartIdIndex();
	invalidateSpatialGrid();
	memset(objList,0,sizeof(GameObjectPtr) * (getMaxObjects() + 1));

	watchList = bindPoolArray(watchListStore, (getMaxObjects() + 1));
	memset(watchList,0,sizeof(GameObjectPtr) * (getMaxObjects() + 1));

	long i = 0;
	long curHandle = 1;
	maxMovers = maxMechs + maxVehicles + numElementals;
	//--------------------------------------------------------------
	// For now, we'll use an array of pointers due to the irritating
	// 'new' for arrays problem...
	if (maxMechs > 0) 
	{
		mechs = bindPoolArray(mechStore, maxMechs);
		if (!mechs)
			Fatal(maxMechs, " GameObjectManager.setNumObjects: cannot malloc mechs ");
	}

	//--------------------------------------------------------------
	// For now, we'll use an array of pointers due to the irritating
	// 'new' for arrays problem...
	if (maxVehicles > 0) 
	{
		vehicles = bindPoolArray(vehicleStore, maxVehicles);
		if (!vehicles)
			Fatal(maxVehicles, " GameObjectManager.setNumObjects: cannot malloc vehicles ");
	}

	//--------------------------------------------------------------
	// For now, we'll use an array of pointers due to the irritating
	// 'new' for arrays problem...
	if (numTerrainObjects > 0) 
	{
		terrainObjects = bindPoolArray(terrainObjectStore, numTerrainObjects);
		if (!terrainObjects)
			Fatal(numTerrainObjects, " GameObjectManager.setNumObjects: cannot malloc terrain objects ");
	}

	//--------------------------------------------------------------
	// For now, we'll use an array of pointers due to the irritating
	// 'new' for arrays problem...
	if (numBuildings > 0) 
	{
		buildings = bindPoolArray(buildingStore, numBuildings);
		if (!buildings)
			Fatal(numBuildings, " GameObjectManager.setNumObjects: cannot malloc buildings ");
	}

	if (numTurrets > 0)
	{
		turrets = turretPool.reset(static_cast<size_t>(numTurrets));
		if ( !turrets )
			Fatal(numTurrets, " GameObjectManager.setNumObjects: cannot malloc Turrets ");
	}

	if (numGates > 0)
	{
		gates = gatePool.reset(static_cast<size_t>(numGates));
		if ( !gates )
			Fatal(numGates, " GameObjectManager.setNumObjects: cannot malloc Gates ");
	}

	//--------------------------------------------------------------
	// For now, we'll use an array of pointers due to the irritating
	// 'new' for arrays problem...
	if (numWeapons > 0) 
	{
		weapons = bindPoolArray(weaponStore, numWeapons);
		if (!weapons)
			Fatal(numWeapons, " GameObjectManager.setNumObjects: cannot malloc weapons ");
	}

	if (numCarnage > 0) 
	{
		carnage = bindPoolArray(carnageStore, numCarnage);
		if (!carnage)
			Fatal(numCarnage, " GameObjectManager.setNumObjects: cannot malloc carnage ");
	}

	if (numArtillery > 0) 
	{
		artillery = bindPoolArray(artilleryStore, numArtillery);
		if (!artillery)
			Fatal(numArtillery, " GameObjectManager.setNumObjects: cannot malloc artillery ");
	}

	useMoverLineOfSightTable = true;
	moverLosEpoch = 0;
	moverLineOfSightTable = static_cast<uint16_t*>(std::calloc(static_cast<size_t>(maxMovers) * static_cast<size_t>(maxMovers), sizeof(uint16_t)));
	if (!moverLineOfSightTable)
		Fatal(numGates, " GameObjectManager.setNumObjects: cannot malloc moverLineOfSightTable ");

	long curTerrObjNum = 0;
	long curBuildingNum = 0;
	long curTurretNum = 0;
	long curGateNum = 0;
	long curArtilleryNum = 0;
	long curCarnageNum = 0;
	long curMechNum = 0;
	long curVehicleNum = 0;
	long curBoltNum = 0;

	long oldBlockNum = -1;
	for (i=0;i<=getMaxObjects();i++)
	{
		//OK.
		// For each object that was saved, Load the data.
		// If objectTypeNum != 0, create the object from the type EXACTLY like we do above.
		// then init from the savedData.
		// Next Object.

		// OBJS records dispatch by tag, including lengths that alias a native size.
		// Files without OBJS retain the old size-based dispatch below.
		file->seekPacket(packetNum);
		DWORD packetSize = file->getPacketSize();
		mc2::save::Bytes slotBytes;
		std::optional<int> slotClass;
		if (objectValues && packetSize != 0) {
			if (packetSize > mc2::save::maxFileBytes) Fatal(0, "Invalid ObjectSlot size");
			slotBytes.resize(packetSize);
			if (file->readPacket(packetNum, slotBytes.data()) != packetSize) Fatal(0, "ObjectSlot read failed");
			slotClass = mc2::save::objectSlotClass(slotBytes);
			if (!slotClass || !mc2::save::validObjectSlot(slotBytes, *slotClass, static_cast<std::uint32_t>(i)))
				Fatal(0, "Invalid ObjectSlot record");
		}
		auto readData = [&]<class Record, class Data>(Data& value, int c) {
			if (objectValues) {
				if (!mc2::save::decodeObjectSlot<Record>(slotBytes, value, c)) Fatal(0, "Invalid ObjectSlot payload");
			} else file->readPacket(packetNum, reinterpret_cast<MemoryPtr>(&value));
		};
		if (packetSize == 0)
		{
			//NO Object stored here.
			// Increment Packet and move on
			// First object in ObjList, for example!!
			packetNum++;
		}
		else if (!objectValues && ((packetSize == sizeof(GameObjectData)) ||
				(packetSize == sizeof(MoverData))))
		{
			STOP(("We saved a pure GameObject or Pure Mover in slot %d, packet %d",i,packetNum));
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kTerrain : packetSize == sizeof(TerrainObjectData))
		{
			//We have a TerrainObject.
			// Get its data.
			TerrainObjectData data{};
			mc2::save::TerrainRecord record;
			if (objectValues) {
				if (!mc2::save::decodeTaggedRecord(slotBytes, record, mc2::save::terrainTag))
					Fatal(0, "Invalid terrain ObjectSlot payload");
				data = record.value;
			} else file->readPacket(packetNum, reinterpret_cast<MemoryPtr>(&data));
			packetNum++;

			TerrainObjectPtr obj = new TerrainObject; 
			objList[i] = terrainObjects[curTerrObjNum] = obj;
			objList[i]->setHandle(i);

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType)	//We have an object type to copy from!!
			{

				obj->init(true, objType);
				obj->setExists(true);
				obj->Load(&data, record.cells.empty() ? nullptr : record.cells.data());
				obj->setDamage(data.damage);
				obj->setRotation(data.rotation);
				obj->refreshStaticFootprint();

				if (data.blockNumber != oldBlockNum)
				{
					oldBlockNum = data.blockNumber;
					Terrain::objBlockInfo[data.blockNumber].firstHandle = i;
				}

				Terrain::objBlockInfo[data.blockNumber].numCollidableObjects++;
				Terrain::objBlockInfo[data.blockNumber].numObjects++;
			}
			else
			{
				MC2_DESTROY(obj, "load_empty_slot");
			}

			curTerrObjNum++;
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kBuilding : packetSize == sizeof(BuildingData))
		{
			//We have a Building.
			BuildingData data{};
			mc2::save::BuildingRecord record;
			if (objectValues) {
				if (!mc2::save::decodeTaggedRecord(slotBytes, record, mc2::save::buildingTag))
					Fatal(0, "Invalid building ObjectSlot payload");
				data = record.value;
			} else file->readPacket(packetNum, reinterpret_cast<MemoryPtr>(&data));
			packetNum++;

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType && objType->getObjectTypeClass() != BUILDING_TYPE)
			{
				mc2::fmt::print_err("[SAVE v1] event=object_skipped reason=wrong_object_type slot={:d} type={:d}\n",
					mc2::fmt::as_i32(i), mc2::fmt::as_i32(data.objectTypeNum));
				objType = nullptr;
			}

			BuildingPtr obj = new Building; 
			objList[i] = buildings[curBuildingNum] = obj;
			objList[i]->setHandle(i);

			if (objType)	//We have an object type to copy from!!
			{

				obj->init(true, objType);
				obj->setExists(true);
				obj->Load(&data, record.cells.empty() ? nullptr : record.cells.data());
				obj->setDamage(data.damage);
				obj->setRotation(data.rotation);

				if (data.blockNumber != oldBlockNum)
				{
					oldBlockNum = data.blockNumber;
					Terrain::objBlockInfo[data.blockNumber].firstHandle = i;
				}

				if ((((static_cast<BuildingTypePtr>(objType))->perimeterAlarmRange > 0.0f) &&
					((static_cast<BuildingTypePtr>(objType))->perimeterAlarmTimer > 0.0f)) ||
					((static_cast<BuildingTypePtr>(objType))->lookoutTowerRange > 0.0f) ||
					((static_cast<BuildingTypePtr>(objType))->sensorRange > 0.0f))
				{
					Terrain::objBlockInfo[data.blockNumber].numCollidableObjects++;
				}

				Terrain::objBlockInfo[data.blockNumber].numObjects++;
			}
			else
			{
				MC2_DESTROY(obj, "load_empty_slot");
			}
			curBuildingNum++;
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kTurret : packetSize == sizeof(TurretData))
		{
			//We have a Turret.
			TurretData data{};
			readData.operator()<mc2::save::TurretRecord>(data, mc2_saved_objects::kTurret);
			packetNum++;

			TurretPtr obj = spawnTurret(i);
			if (obj != turrets[curTurretNum])
				Fatal(curTurretNum, " GameObjectManager.Load: turret slot order mismatch ");

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType)	//We have an object type to copy from!!
			{

				obj->init(true, objType);
				obj->setExists(true);
				obj->Load(&data);
				obj->setDamage(data.damage);
				obj->setRotation(data.rotation);

				if (data.blockNumber != oldBlockNum)
				{
					oldBlockNum = data.blockNumber;
					Terrain::objBlockInfo[data.blockNumber].firstHandle = i;
				}

				Terrain::objBlockInfo[data.blockNumber].numCollidableObjects++;
				Terrain::objBlockInfo[data.blockNumber].numObjects++;
			}
			else
			{
				MC2_DESTROY(obj, "load_empty_slot");
			}
			curTurretNum++;
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kGate : packetSize == sizeof(GateData))
		{
			//We have a Gate.
			GateData data{};
			readData.operator()<mc2::save::GateRecord>(data, mc2_saved_objects::kGate);
			packetNum++;

			GatePtr obj = spawnGate(i);
			if (obj != gates[curGateNum])
				Fatal(curGateNum, " GameObjectManager.Load: gate slot order mismatch ");

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType)	//We have an object type to copy from!!
			{

				obj->init(true, objType);
				obj->setExists(true);
				obj->Load(&data);
				obj->setDamage(data.damage);
				obj->setRotation(data.rotation);

				if (data.blockNumber != oldBlockNum)
				{
					oldBlockNum = data.blockNumber;
					Terrain::objBlockInfo[data.blockNumber].firstHandle = i;
				}

				Terrain::objBlockInfo[data.blockNumber].numCollidableObjects++;
				Terrain::objBlockInfo[data.blockNumber].numObjects++;
			}
			else
			{
				MC2_DESTROY(obj, "load_empty_slot");
			}
			curGateNum++;
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kArtillery : packetSize == sizeof(ArtilleryData))
		{
			//We have an Artillery.
			ArtilleryData data{};
			readData.operator()<mc2::save::ArtilleryRecord>(data, mc2_saved_objects::kArtillery);
			packetNum++;

			ArtilleryPtr obj = new Artillery; 
			objList[i] = artillery[curArtilleryNum] = obj;
			objList[i]->setHandle(i);

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType)	//We have an object type to copy from!!
			{

				obj->init(true, objType);
				obj->setExists(true);
				obj->Load(&data);
			}
			else
			{
				// An unused pool slot keeps its saved stamp: the constructor stamps scenarioTime, so a re-save would differ.
				obj->info.strike.contactUpdate = data.info.strike.contactUpdate;
				MC2_DESTROY(obj, "load_empty_slot");
			}
			curArtilleryNum++;
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kCarnage : packetSize == sizeof(CarnageData))
		{
			//We have a Carnage.
			CarnageData data{};
			GameObjectWatchID hitAttacker = 0;
			if (objectValues) {
				if (!mc2::save::decodeObjectSlot<mc2::save::CarnageRecord>(slotBytes, data, mc2_saved_objects::kCarnage, &hitAttacker))
					Fatal(0, "Invalid ObjectSlot payload");
			} else file->readPacket(packetNum, reinterpret_cast<MemoryPtr>(&data));
			packetNum++;

			CarnagePtr obj = new Carnage; 
			objList[i] = carnage[curCarnageNum] = obj;
			objList[i]->setHandle(i);

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType)	//We have an object type to copy from!!
			{

				obj->init(true, objType);
				obj->setExists(true);
				obj->Load(&data, hitAttacker);
			}
			else
			{
				MC2_DESTROY(obj, "load_empty_slot");
			}
			curCarnageNum++;
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kMech : packetSize == sizeof(MechData))
		{
			//We have a BattleMech.
			MechData data{};
			mc2::save::MechRecord record;
			if (objectValues) {
				if (!mc2::save::decodeTaggedRecord(slotBytes, record, mc2::save::mechTag))
					Fatal(0, "Unsupported or invalid mech ObjectSlot version/payload");
				data = record.value;
			} else {
				file->readPacket(packetNum, reinterpret_cast<MemoryPtr>(&data));
				record.value = data;
			}
			packetNum++;

			BattleMechPtr obj = new BattleMech; 
			objList[i] = mechs[curMechNum] = obj;
			objList[i]->setHandle(i);

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType)	//We have an object type to copy from!!
			{

				// An imported chassis (the type has no body of its own), or a chosen one that is not the chassis this type names.
				const char* typeName = objType->getAppearanceTypeName();
				obj->chassisStem = BattleMech::savedChassisStem(data, typeName);
				if (typeName && obj->chassisStem.empty()) obj->init(true, objType);
				else obj->initWithAppearance(true, objType, obj->chassisStem);
				obj->setExists(true);
				record.load(*obj);
			}
			else
			{
				MC2_DESTROY(obj, "load_empty_slot");
			}
			curMechNum++;
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kVehicle : packetSize == sizeof(GroundVehicleData))
		{
			//We have a groundVehicle.
			GroundVehicleData data{};
			readData.operator()<mc2::save::VehicleRecord>(data, mc2_saved_objects::kVehicle);
			packetNum++;

			GroundVehiclePtr obj = new GroundVehicle; 
			objList[i] = vehicles[curVehicleNum] = obj;
			objList[i]->setHandle(i);

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType)	//We have an object type to copy from!!
			{

				obj->init(true, objType);
				obj->setExists(true);
				obj->Load(&data);
			}
			else
			{
				MC2_DESTROY(obj, "load_empty_slot");
			}
			curVehicleNum++;
		}
		else if (objectValues ? slotClass == mc2_saved_objects::kBolt : packetSize == sizeof(WeaponBoltData))
		{
			//We have a WeaponBolt.
			WeaponBoltData data{};
			mc2::save::WeaponBoltRecord record{data};
			if (objectValues) {
				if (!mc2::save::readWeaponBoltRecord(slotBytes, record)) Fatal(0, "Invalid bolt ObjectSlot payload");
			} else file->readPacket(packetNum, reinterpret_cast<MemoryPtr>(&data));
			packetNum++;

			WeaponBoltPtr obj = new WeaponBolt; 
			objList[i] = weapons[curBoltNum] = obj;
			objList[i]->setHandle(i);

			ObjectTypePtr objType = savedObjectType(data.objectTypeNum, i);
			if (objType)	//We have an object type to copy from!!
			{

				obj->init(true, objType);
				obj->setExists(true);
				obj->Load(&data, record.aimedTargetWID);
			}
			else
			{
				MC2_DESTROY(obj, "load_empty_slot");
			}
			curBoltNum++;
		}
		else
		{
			// checkSavedObjects refuses such a file before the mission is torn down; this keeps the loader from
			// re-reading the same packet if one gets here anyway.
			mc2::fmt::print_err("[SAVE v1] event=object_skipped reason=unknown_record_size slot={:d} packet={:d} size={:d}\n", mc2::fmt::as_i32(i), mc2::fmt::as_i32(packetNum), mc2::fmt::as_i32(static_cast<int>(packetSize)));
			packetNum++;
		}
	}

	if (curTerrObjNum != numTerrainObjects)
		STOP(("Didn't load %d but instead %d TerrainObjects",numTerrainObjects,curTerrObjNum));

	if (curBuildingNum != numBuildings)
		STOP(("Didn't load %d but instead %d Buildings",numBuildings,curBuildingNum));

	if (curTurretNum != numTurrets)
		STOP(("Didn't load %d but instead %d Turrets",numTurrets,curTurretNum));

	if (curGateNum != numGates)
		STOP(("Didn't load %d but instead %d Gates",numGates,curGateNum));

	if (curArtilleryNum != numArtillery)
		STOP(("Didn't load %d but instead %d Artillery",numArtillery,curArtilleryNum));

	if (curCarnageNum != numCarnage)
		STOP(("Didn't load %d but instead %d Carnage",numCarnage,curCarnageNum));

	if (curMechNum != maxMechs)
		STOP(("Didn't load %d but instead %d Mechs",maxMechs,curMechNum));

	if (curVehicleNum != maxVehicles)
		STOP(("Didn't load %d but instead %d Vehicles",maxVehicles,curVehicleNum));

	if (curBoltNum != numWeapons)
		STOP(("Didn't load %d but instead %d WeaponBolts",numWeapons,curBoltNum));

	rebuildCollidableList = true;

	//---------------------------------------------------
	// Finally, let's build the control building lists...
	for (i = 0; i < numTurrets; i++) 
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

	for (i = 0; i < numGates; i++) 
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

	//-----------------------------------------------------------------------------------
	// Create list of special buildings.  These buildings will be updated at least once
	// every frame regardless of where they are on the terrain and what is visible.
	// This is because perimeter alarms and lookout buildings and ????? must work even
	// if the player is NOT looking at them!!
	for (i=0;i<numBuildings;i++)
	{
		if (buildings[i]->isSpecialBuilding())
		{
			if (mc2_saved_objects::listHasRoom(numSpecialBuildings, MAX_SPECIAL_BUILDINGS))
				specialBuildings[numSpecialBuildings++] = buildings[i];
			else
				std::fprintf(stderr, "[OBJ_LIST v1] list=specialBuildings full=%d, building skipped\n", MAX_SPECIAL_BUILDINGS);
		}
	}
	
 	//--------------------------------------------------------------------
	//Now, lets point every lit building to at least one power generator.
	for (i=0;i<numBuildings;i++)
	{
		if (buildings[i]->isPowerSource())
		{
			if (mc2_saved_objects::listHasRoom(numPowerGenerators, MAX_POWER_GENERATORS))
				powerGenerators[numPowerGenerators++] = buildings[i];
			else
				std::fprintf(stderr, "[OBJ_LIST v1] list=powerGenerators full=%d, building skipped\n", MAX_POWER_GENERATORS);
		}
	}
	
	GameObject::setInitialize(false);

	//Reload the Object Watchers
	mc2::save::SavedWatchList watches;
	const auto slots = static_cast<std::size_t>(getMaxObjects() + 1);
	if (watchValues) {
		file->seekPacket(packetNum);
		if (file->getPacketSize() != 12 + slots * 4) Fatal(0, "Invalid watch list packet size");
		mc2::save::Bytes bytes(file->getPacketSize());
		if (file->readPacket(packetNum, bytes.data()) != bytes.size() ||
			!mc2::save::decodeTaggedRecord(bytes, watches, mc2::save::watchListTag) ||
			watches.indices.size() != slots) Fatal(0, "Invalid watch list value record");
	} else {
		watches.indices.resize(slots);
		file->readPacket(packetNum, reinterpret_cast<MemoryPtr>(watches.indices.data()));
	}
	const auto& watchSave = watches.indices;
	packetNum++;

	//Find the watchID from the watchlist for this object.
	// If none, let it be.  It'll be zero already
	// DO NOT CALL getWatchID!!!!!!!
	// That will assign them to objects which don't have them!!!!
	// WATCHID-LOAD-GUARD-1: watchSave[] is untrusted on-disk data. A corrupt or
	// cross-version save can hold an index outside [0, maxObj]; objList is sized
	// maxObj+1. Validate each entry before dereferencing objList. On an invalid
	// index, invalidate that watch slot (treat the saved object reference as
	// gone) and continue — never OOB-read objList, never crash the load. Loop is
	// bounded by the allocated capacity (getMaxObjects()), not any serialized
	// value.
	const long _maxObj = getMaxObjects();
	for (int j=0;j<mc2_saved_objects::watchRestoreCount(_maxObj);j++)
	{
		const int32_t _idx = watchSave[j];
		if (!mc2watch::isValidWatchSaveIndex(_idx, _maxObj))
		{
			watchList[j] = nullptr;
			mc2_watchidLoadDiag("watchSave", static_cast<long>(_idx), _maxObj);
			continue;
		}
		watchList[j] = objList[_idx];
	}

	auto restorePower = [&](TerrainObjectPtr object) {
		auto* source = getByWatchID(object->powerSupply);
		if (source && source->isPowerSource()) return;
		object->powerSupply = 0;
		if (numPowerGenerators)
			assignNearestPowerSupply(object, std::span(powerGenerators, numPowerGenerators));
	};
	for (i=0;i<numBuildings;i++) restorePower(buildings[i]);
	for (i=0;i<numTerrainObjects;i++) restorePower(terrainObjects[i]);

	return packetNum;
}

std::vector<uint8_t> GameObjectManager::saveAnimationState() {
    mc2::save::Archive archive;
    uint32_t state = mc2GetSimRngState(), draws = SimRandomDraws();
    uint32_t animState = mc2_anim_rng::state(), animDraws = mc2_anim_rng::drawCount();
    uint32_t count = 0;
    for (long i = 1; i <= getMaxObjects(); ++i)
        if (objList[i] && objList[i]->getExists() && objList[i]->getAppearance() &&
            objList[i]->getAppearance()->simulationOwned()) ++count;
    archive(state, draws, animState, animDraws, count);
    for (long i = 1; i <= getMaxObjects(); ++i) {
        auto* object = objList[i];
        if (!object || !object->getExists() || !object->getAppearance() ||
            !object->getAppearance()->simulationOwned()) continue;
        int32_t handle = static_cast<int32_t>(i);
        archive(handle, *object->getAppearance()->simulationAnimation());
    }
    // Pool order: the sim updates turrets, buildings, ... in pool order and a load fills each pool in handle order, so objects
    // that draw from the sim RNG in the same tick (idle turrets) would draw in a different order after a load.
    auto poolOrder = [&](auto pool) {
        std::vector<int32_t> handles;
        if (pool.data() && pool.size() <= mc2::save::maxSequenceLength) {
            handles.reserve(pool.size());
            for (auto* object : pool) handles.push_back(object ? static_cast<int32_t>(object->getHandle()) : -1);
        }
        return handles;
    };
    mc2::save::AnimationTail tail;
    tail.order[0] = poolOrder(std::span(turrets, static_cast<size_t>(numTurrets)));
    tail.order[1] = poolOrder(std::span(buildings, static_cast<size_t>(numBuildings)));
    tail.order[2] = poolOrder(std::span(gates, static_cast<size_t>(numGates)));
    tail.order[3] = poolOrder(std::span(artillery, static_cast<size_t>(numArtillery)));
    tail.order[4] = poolOrder(std::span(carnage, static_cast<size_t>(numCarnage)));
    tail.order[5] = poolOrder(std::span(weapons, static_cast<size_t>(numWeapons)));
    // Sensor scan state: one team scans per tick and getSensorsActive reads the flag the scans leave; mission scripts branch on it.
    tail.scanCursor = SensorManager ? static_cast<int32_t>(SensorManager->getScanCursor()) : 0;
    tail.enemyInLOS = SensorSystemManager::enemyInLOS;
    mc2::save::writeAnimationTail(archive, tail);
    if (!archive.good()) Fatal(0, "Unable to serialize authoritative animation state");
    return archive.bytes();
}
bool GameObjectManager::restoreAnimationState(const std::vector<uint8_t>& bytes, uint32_t sectionVersion) {
    mc2::save::Archive archive(bytes);
    archive.sectionVersion = sectionVersion;
    uint32_t state = 0, draws = 0, animState = 0, animDraws = 0, count = 0;
    archive(state, draws, animState, animDraws, count);
    if (!archive.good() || count > static_cast<uint32_t>(getMaxObjects())) return false;
    std::vector<std::pair<int32_t, mc2::sim::UnitAnimState>> states;
    int32_t previousHandle = 0;
    for (uint32_t i = 0; i < count; ++i) {
        int32_t handle = 0;
        mc2::sim::UnitAnimState animation;
        archive(handle, animation);
        if (!archive.good() || handle < 1 || handle > getMaxObjects() ||
              !objList[handle] || !objList[handle]->getAppearance() ||
              !objList[handle]->getAppearance()->simulationOwned()) return false;
        const auto& expected = *objList[handle]->getAppearance()->simulationAnimation();
        if (handle <= previousHandle ||
            animation.nodeUsed.size() != expected.nodeUsed.size() ||
            animation.nodeRecycle.size() != expected.nodeRecycle.size()) return false;
        states.emplace_back(handle, std::move(animation));
        previousHandle = handle;
    }
    // Pool orders follow the animation states; saves written before them end there. The sensor scan state follows the orders; older saves keep the defaults.
    mc2::save::AnimationTail tail;
    tail.enemyInLOS = SensorSystemManager::enemyInLOS;
    mc2::save::readAnimationTail(archive, tail, Team::numTeams, SensorManager != nullptr);
    auto& order = tail.order;
    if (!archive.finish()) return false;
    if (tail.hasScan) SensorManager->restoreScan(tail.scanCursor, tail.enemyInLOS);
    mc2::save::applyPoolOrder(std::span(turrets, static_cast<size_t>(numTurrets)), order[0], objList, getMaxObjects());
    mc2::save::applyPoolOrder(std::span(buildings, static_cast<size_t>(numBuildings)), order[1], objList, getMaxObjects());
    mc2::save::applyPoolOrder(std::span(gates, static_cast<size_t>(numGates)), order[2], objList, getMaxObjects());
    mc2::save::applyPoolOrder(std::span(artillery, static_cast<size_t>(numArtillery)), order[3], objList, getMaxObjects());
    mc2::save::applyPoolOrder(std::span(carnage, static_cast<size_t>(numCarnage)), order[4], objList, getMaxObjects());
    mc2::save::applyPoolOrder(std::span(weapons, static_cast<size_t>(numWeapons)), order[5], objList, getMaxObjects());
    for (auto& [handle, animation] : states) {
        auto* appearance = objList[handle]->getAppearance();
        *appearance->simulationAnimation() = std::move(animation);
        appearance->simPose->ready = false;
        appearance->refreshSimPose();
    }
    mc2RestoreSimRngState(state); RestoreSimRandomDraws(draws);
    mc2_anim_rng::restore(animState, animDraws);
    return true;
}
