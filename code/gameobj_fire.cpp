// GameObject: the weapon fire chunk -- its debug and log writers, target builders, pack, unpack and equality.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "gameobj_internal.h"


//---------------------------------------------------------------------------

void DebugWeaponFireChunk (WeaponFireChunkPtr chunk1, WeaponFireChunkPtr chunk2, GameObjectPtr attacker) {

	beginChunkReport();

	char outString[512];

	if (attacker) {
		if (attacker->isMover()) {
			(*std::format_to_n(outString, sizeof(outString) - 1, "attacker = {} ({:d})\n", mc2::fmt::safe(attacker->getName()), mc2::fmt::as_i32(attacker->getPartId())).out = '\0');
			strcat(ChunkDebugMsg, outString);
			}
		else {
			(*std::format_to_n(outString, sizeof(outString) - 1, "attacker = objClass {:d} ({:d})\n", mc2::fmt::as_i32(attacker->getObjectClass()), mc2::fmt::as_i32(attacker->getPartId())).out = '\0');
			strcat(ChunkDebugMsg, outString);
		}
		}
	else
		strcat(ChunkDebugMsg, "attacker = ???\n");

	if (chunk1) {
		strcat(ChunkDebugMsg, "\nCHUNK1\n");

		GameObjectPtr target = nullptr;
		glm::vec3 targetPoint;
		targetPoint = glm::vec3(0.0f);
		bool isTargetPoint = false;
		if (chunk1->targetType == WEAPONFIRECHUNK_TARGET_MOVER)
			target = static_cast<GameObjectPtr>(MPlayer->moverRoster[chunk1->targetId]);
		else if (chunk1->targetType == WEAPONFIRECHUNK_TARGET_TERRAIN)
			target = ObjectManager->findByPartId(chunk1->targetId);
		else if (chunk1->targetType == WEAPONFIRECHUNK_TARGET_SPECIAL)
			target = ObjectManager->findByPartId(chunk1->targetId);
		else if (chunk1->targetType == WEAPONFIRECHUNK_TARGET_LOCATION) {
			targetPoint.x = static_cast<float>(chunk1->targetCell[1]) * Terrain::worldUnitsPerCell + Terrain::worldUnitsPerCell / 2 - Terrain::worldUnitsMapSide / 2;
			targetPoint.y = (Terrain::worldUnitsMapSide / 2) - (static_cast<float>(chunk1->targetCell[0]) * Terrain::worldUnitsPerCell) - Terrain::worldUnitsPerCell / 2;
			targetPoint.z = TerrainRuntime::groundElevation(targetPoint);
			isTargetPoint = true;
		}

		if (target) {
			if (target->isMover()) {
				(*std::format_to_n(outString, sizeof(outString) - 1, "target = {} ({:d})\n", mc2::fmt::safe(target->getName()), mc2::fmt::as_i32(target->getPartId())).out = '\0');
				strcat(ChunkDebugMsg, outString);
				}
			else {
				(*std::format_to_n(outString, sizeof(outString) - 1, "target = objClass {:d} ({:d})\n", mc2::fmt::as_i32(target->getObjectClass()), mc2::fmt::as_i32(target->getPartId())).out = '\0');
				strcat(ChunkDebugMsg, outString);
			}
			}
		else if (isTargetPoint) {
			(*std::format_to_n(outString, sizeof(outString) - 1, "target point = ({:f}, {:f}, {:f})\n", targetPoint.x, targetPoint.y, targetPoint.z).out = '\0');
			strcat(ChunkDebugMsg, outString);
			}
		else {
			strcat(ChunkDebugMsg, "target = ???\n");
		}

		(*std::format_to_n(outString, sizeof(outString) - 1, "targetType = {:d}\n", mc2::fmt::as_i32(chunk1->targetType)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "targetId = {:d}\n", mc2::fmt::as_i32(chunk1->targetId)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "specialType = {:d}\n", mc2::fmt::as_i32(chunk1->specialType)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "specialId = {:d}\n", mc2::fmt::as_i32(chunk1->specialId)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "targetCell = [{:d}, {:d}]\n", mc2::fmt::as_i32(chunk1->targetCell[0]), mc2::fmt::as_i32(chunk1->targetCell[1])).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "weaponIndex = {:d}\n", mc2::fmt::as_i32(chunk1->weaponIndex)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "hit = {:c}\n", mc2::fmt::as_char(chunk1->hit ? 'T' : 'N')).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "entryAngle = {:d}\n", mc2::fmt::as_i32(chunk1->entryAngle)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "numMissiles = {:d}\n", mc2::fmt::as_i32(chunk1->numMissiles)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "hitLocation = {:d}\n", mc2::fmt::as_i32(chunk1->hitLocation)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "data = {:x}\n", mc2::fmt::as_u32(chunk1->data)).out = '\0');
		strcat(ChunkDebugMsg, outString);
	}

	if (chunk2) {
		strcat(ChunkDebugMsg, "\nCHUNK2\n");

		GameObjectPtr target = nullptr;
		glm::vec3 targetPoint;
		targetPoint = glm::vec3(0.0f);
		bool isTargetPoint = false;
		if (chunk2->targetType == WEAPONFIRECHUNK_TARGET_MOVER)
			target = static_cast<GameObjectPtr>(MPlayer->moverRoster[chunk2->targetId]);
		else if (chunk2->targetType == WEAPONFIRECHUNK_TARGET_TERRAIN)
			target = ObjectManager->findByPartId(chunk2->targetId);
		else if (chunk2->targetType == WEAPONFIRECHUNK_TARGET_SPECIAL)
			target = ObjectManager->findByPartId(chunk2->targetId);
		else if (chunk2->targetType == WEAPONFIRECHUNK_TARGET_LOCATION) {
			targetPoint.x = static_cast<float>(chunk2->targetCell[1]) * Terrain::worldUnitsPerCell + Terrain::worldUnitsPerCell / 2 - Terrain::worldUnitsMapSide / 2;
			targetPoint.y = (Terrain::worldUnitsMapSide / 2) - (static_cast<float>(chunk2->targetCell[0]) * Terrain::worldUnitsPerCell) - Terrain::worldUnitsPerCell / 2;
			targetPoint.z = TerrainRuntime::groundElevation(targetPoint);
			isTargetPoint = true;
		}

		if (target) {
			if (target->isMover()) {
				(*std::format_to_n(outString, sizeof(outString) - 1, "target = {} ({:d})\n", mc2::fmt::safe(target->getName()), mc2::fmt::as_i32(target->getPartId())).out = '\0');
				strcat(ChunkDebugMsg, outString);
				}
			else {
				(*std::format_to_n(outString, sizeof(outString) - 1, "target = objClass {:d} ({:d})\n", mc2::fmt::as_i32(target->getObjectClass()), mc2::fmt::as_i32(target->getPartId())).out = '\0');
				strcat(ChunkDebugMsg, outString);
			}
			}
		else if (isTargetPoint) {
			(*std::format_to_n(outString, sizeof(outString) - 1, "target point = ({:f}, {:f}, {:f})\n", targetPoint.x, targetPoint.y, targetPoint.z).out = '\0');
			strcat(ChunkDebugMsg, outString);
			}
		else {
			strcat(ChunkDebugMsg, "target = ???\n");
		}

		(*std::format_to_n(outString, sizeof(outString) - 1, "targetType = {:d}\n", mc2::fmt::as_i32(chunk2->targetType)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "targetId = {:d}\n", mc2::fmt::as_i32(chunk2->targetId)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "specialType = {:d}\n", mc2::fmt::as_i32(chunk2->specialType)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "specialId = {:d}\n", mc2::fmt::as_i32(chunk2->specialId)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "targetCell = [{:d}, {:d}]\n", mc2::fmt::as_i32(chunk2->targetCell[0]), mc2::fmt::as_i32(chunk1->targetCell[1])).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "weaponIndex = {:d}\n", mc2::fmt::as_i32(chunk2->weaponIndex)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "hit = {:c}\n", mc2::fmt::as_char(chunk2->hit ? 'T' : 'N')).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "entryAngle = {:d}\n", mc2::fmt::as_i32(chunk2->entryAngle)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "numMissiles = {:d}\n", mc2::fmt::as_i32(chunk2->numMissiles)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "hitLocation = {:d}\n", mc2::fmt::as_i32(chunk2->hitLocation)).out = '\0');
		strcat(ChunkDebugMsg, outString);

		(*std::format_to_n(outString, sizeof(outString) - 1, "data = {:x}\n", mc2::fmt::as_u32(chunk2->data)).out = '\0');
		strcat(ChunkDebugMsg, outString);
	}

	File debugFile;
	debugFile.create("wfchunk.dbg");
	debugFile.writeString(ChunkDebugMsg);
	debugFile.close();

	ExceptionGameMsg = ChunkDebugMsg;
}

//---------------------------------------------------------------------------

void LogWeaponFireChunk (WeaponFireChunkPtr chunk, GameObjectPtr attacker, GameObjectPtr target) {
	// COMBAT-TRACE-1: every weapon fire (mech/vehicle/turret — all 10 fire sites) routes
	// through here, so emitting one diagnostic event captures all combat engagement
	// headlessly: attacker/target watch-IDs + team-IDs. Opt-in via MC2_DIAG_TAGS=...,COMBAT;
	// the tagEnabled() short-circuit makes it zero-cost otherwise. getWatchID(false) avoids
	// the assign side-effect in this trace path (live combatants already have a WID).
	if (mc2_diag::tagEnabled("COMBAT") && attacker && target) {
		char _cbf[160];
		(*std::format_to_n(_cbf, (sizeof(_cbf)) - 1,
			"{{\"ev\":\"fire\",\"a_wid\":{:d},\"a_team\":{:d},\"t_wid\":{:d},\"t_team\":{:d}}}",
			mc2::fmt::as_u32(attacker->getWatchID(false)), mc2::fmt::as_i32(attacker->getTeamId()),
			mc2::fmt::as_u32(target->getWatchID(false)), mc2::fmt::as_i32(target->getTeamId())).out = '\0');
		mc2_diag::writeEvent("COMBAT", 1, g_mc2FrameCounter.load(std::memory_order_relaxed), _cbf);
	}
}

//---------------------------------------------------------------------------

void WeaponFireChunk::buildMoverTarget (GameObjectPtr target,
										long _weaponIndex,
										bool _hit,
										float _entryAngle,
										long _numMissiles,
										long _hitLocation) {

	targetType = WEAPONFIRECHUNK_TARGET_MOVER;
	targetId = (static_cast<MoverPtr>(target))->getNetRosterIndex();
	weaponIndex = _weaponIndex;
	hit = _hit;
	if ((_entryAngle >= -45.0) && (_entryAngle <= 45.0))
		entryAngle = 0; //MECH_HIT_ARC_FRONT;
	else if ((_entryAngle  > -135.0) && (_entryAngle < -45.0))
		entryAngle = 2; //MECH_HIT_ARC_LEFT;
	else if ((_entryAngle > 45.0) && (_entryAngle < 135))
		entryAngle = 3; //MECH_HIT_ARC_RIGHT;
	else
		entryAngle = 1; //MECH_HIT_ARC_REAR;
	numMissiles = _numMissiles;
	hitLocation = _hitLocation;

	Assert((targetId > -1) && (targetId < MAX_MULTIPLAYER_MOVERS), targetId, " WeaponFireChunk.buildMoverTarget: bad targetId ");
	Assert(weaponIndex <= WEAPONFIRECHUNK_WEAPON_MASK, weaponIndex, " WeaponFireChunk.buildMoverTarget: weaponIndex does not fit the packed field ");
	Assert((numMissiles > -1) && (numMissiles < 16), numMissiles, " WeaponFireChunk.buildMoverTarget: bad numMissiles ");
	Assert((hitLocation > -2) && (hitLocation < 12), hitLocation, " WeaponFireChunk.buildMoverTarget: bad hitLocation ");

	data = 0;
}

//---------------------------------------------------------------------------

void WeaponFireChunk::buildTerrainTarget (GameObjectPtr target,
										  long _weaponIndex,
										  bool _hit,
										  long _numMissiles) {

	targetType = WEAPONFIRECHUNK_TARGET_TERRAIN;
	targetId = target->getPartId();

	//target->getCellPosition(targetCell[0], targetCell[1]);

	weaponIndex = _weaponIndex;
	hit = _hit;
	numMissiles = _numMissiles;

	Assert(target->getPartId() != -1, target->getObjectClass(), " WeaponFireChunk.buildTerrainTarget: -1 partId ");

	data = 0;
}

//---------------------------------------------------------------------------

void WeaponFireChunk::buildCameraDroneTarget (GameObjectPtr target,
											  long _weaponIndex,
											  bool _hit,
											  float _entryAngle,
											  long _numMissiles) {

	targetType = WEAPONFIRECHUNK_TARGET_SPECIAL;
	targetId = target->getPartId();

	specialType = WEAPONFIRECHUNK_SPECIAL_CAMERADRONE;
	specialId = targetId - MIN_CAMERA_DRONE_ID;

	weaponIndex = _weaponIndex;
	hit = _hit;
	if ((_entryAngle >= -45.0) && (_entryAngle <= 45.0))
		entryAngle = 0; //MECH_HIT_ARC_FRONT;
	else if ((_entryAngle  > -135.0) && (_entryAngle < -45.0))
		entryAngle = 2; //MECH_HIT_ARC_LEFT;
	else if ((_entryAngle > 45.0) && (_entryAngle < 135))
		entryAngle = 3; //MECH_HIT_ARC_RIGHT;
	else
		entryAngle = 1; //MECH_HIT_ARC_REAR;
	numMissiles = _numMissiles;
	data = 0;
}

//---------------------------------------------------------------------------

void WeaponFireChunk::buildLocationTarget (glm::vec3 location,
										   long _weaponIndex,
										   bool _hit,
										   long _numMissiles) {

	targetType = WEAPONFIRECHUNK_TARGET_LOCATION;
	land->worldToCell(location, targetCell[0], targetCell[1]);
	weaponIndex = _weaponIndex;
	hit = _hit;
	numMissiles = _numMissiles;

	data = 0;
}

//---------------------------------------------------------------------------

#ifdef _DEBUG
#define DEBUG_WEAPONFIRECHUNK
#endif

void WeaponFireChunk::pack (GameObjectPtr attacker) {

	data = 0;

	switch (targetType) {
		case WEAPONFIRECHUNK_TARGET_MOVER:
			//------------------------
			// Mover Target...
			// current size is 23 bits
			data |= entryAngle;
			data <<= WEAPONFIRECHUNK_HITLOCATION_BITS;
			data |= (hitLocation + 2);
			data <<= WEAPONFIRECHUNK_MOVERINDEX_BITS;
			data |= targetId;
			if (numMissiles > 0) {
				//------------------------------
				// Weapon is a missile weapon...
				data <<= WEAPONFIRECHUNK_MISSILES_BITS;
				data |= numMissiles;
			}
			data <<= WEAPONFIRECHUNK_HIT_BITS;
			break;
		case WEAPONFIRECHUNK_TARGET_TERRAIN:
			//-------------------------
			// Terrain Object Target...
			// current size is 
			data |= terrain_part_chunk::pack(targetId);
			if (numMissiles > 0) {
				//------------------------------
				// Weapon is a missile weapon...
				data <<= WEAPONFIRECHUNK_MISSILES_BITS;
				data |= numMissiles;
			}
			data <<= WEAPONFIRECHUNK_HIT_BITS;
			break;
		case WEAPONFIRECHUNK_TARGET_SPECIAL:
			data |= entryAngle;
			data <<= WEAPONFIRECHUNK_SPECIALTYPE_BITS;
			data |= specialType;
			data <<= WEAPONFIRECHUNK_SPECIALID_BITS;
			data |= specialId;
			if (numMissiles > 0) {
				//------------------------------
				// Weapon is a missile weapon...
				data <<= WEAPONFIRECHUNK_MISSILES_BITS;
				data |= numMissiles;
			}
			data <<= WEAPONFIRECHUNK_HIT_BITS;
			break;
		case WEAPONFIRECHUNK_TARGET_LOCATION:
			//-----------------------------------------
			// Must be a Location Target (or a Miss)...
			data |= targetCell[0];
			data <<= WEAPONFIRECHUNK_CELLPOS_BITS;
			data |= targetCell[1];
			if (numMissiles > 0) {
				//------------------------------
				// Weapon is a missile weapon...
				data <<= WEAPONFIRECHUNK_MISSILES_BITS;
				data |= numMissiles;
			}
			data <<= WEAPONFIRECHUNK_HIT_BITS;
			break;
	}
	if (hit)
		data |= 1;
	data <<= WEAPONFIRECHUNK_WEAPON_BITS;
	data |= weaponIndex;
	data <<= WEAPONFIRECHUNK_TARGETTYPE_BITS;
	data |= targetType;

#ifdef DEBUG_WEAPONFIRECHUNK
	//-------------------------
	// Lots'a error checking...
	if ((targetType < 0) || (targetType > 3)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.pack: bad targetType {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(targetType)).out = '\0');
		Assert(false, targetType, errMsg);
	}
	if ((weaponIndex < 0) || (weaponIndex > 31)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.pack: bad weaponIndex {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(weaponIndex)).out = '\0');
		Assert(false, weaponIndex, errMsg);
	}
	if ((hitLocation < -1) || (hitLocation >= 12)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.pack: bad hitLocation {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(hitLocation)).out = '\0');
		Assert(false, hitLocation, errMsg);
	}
	if ((entryAngle < 0) || (entryAngle > 3)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.pack: bad entryAngle {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(entryAngle)).out = '\0');
		Assert(false, entryAngle, errMsg);
	}
	if ((numMissiles < 0) || (numMissiles > 15)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.pack: bad numMissiles {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(numMissiles)).out = '\0');
		Assert(false, numMissiles, errMsg);
	}
#endif

}

//---------------------------------------------------------------------------

void WeaponFireChunk::unpack (GameObjectPtr attacker) {

	unsigned long tempData = data;

	targetType = (tempData & WEAPONFIRECHUNK_TARGETTYPE_MASK);
	tempData >>= WEAPONFIRECHUNK_TARGETTYPE_BITS;

	weaponIndex = (tempData & WEAPONFIRECHUNK_WEAPON_MASK);
	tempData >>= WEAPONFIRECHUNK_WEAPON_BITS;

	hit = ((tempData & WEAPONFIRECHUNK_HIT_MASK) != 0) ? true : false;
	tempData >>= WEAPONFIRECHUNK_HIT_BITS;

	bool isMissileWeapon = false;
	if (attacker->isMover()) {
		long itemIndex = (static_cast<MoverPtr>(attacker))->numOther + weaponIndex;
		isMissileWeapon = (static_cast<MoverPtr>(attacker))->isWeaponMissile(itemIndex);
		}
	else if (attacker->getObjectClass() == TURRET) {
		//----------------------
		// Attacker is turret...
		isMissileWeapon = (static_cast<Turret*>(attacker))->isWeaponMissile(weaponIndex);
	}

	switch (targetType) {
		case WEAPONFIRECHUNK_TARGET_MOVER:
			//----------------
			// Mover Target...
			if (isMissileWeapon) {
				numMissiles = (tempData & WEAPONFIRECHUNK_MISSILES_MASK);
				tempData >>= WEAPONFIRECHUNK_MISSILES_BITS;
			}

			targetId = (tempData & WEAPONFIRECHUNK_MOVERINDEX_MASK);
			tempData >>= WEAPONFIRECHUNK_MOVERINDEX_BITS;

			hitLocation = ((tempData & WEAPONFIRECHUNK_HITLOCATION_MASK) - 2);
			tempData >>= WEAPONFIRECHUNK_HITLOCATION_BITS;

			entryAngle = (tempData & WEAPONFIRECHUNK_ENTRYQUAD_MASK);
			break;
		case WEAPONFIRECHUNK_TARGET_TERRAIN:
			//-------------------------
			// Terrain Object Target...
			if (isMissileWeapon) {
				numMissiles = (tempData & WEAPONFIRECHUNK_MISSILES_MASK);
				tempData >>= WEAPONFIRECHUNK_MISSILES_BITS;
			}
			targetId = terrain_part_chunk::unpack(tempData & WEAPONFIRECHUNK_TARGETID_MASK).value_or(-1);
			tempData >>= WEAPONFIRECHUNK_TARGETID_BITS;
			break;
		case WEAPONFIRECHUNK_TARGET_SPECIAL:
			//-----------------------
			// Special (Train, CameraDrone) Object Target...
			if (isMissileWeapon) {
				numMissiles = (tempData & WEAPONFIRECHUNK_MISSILES_MASK);
				tempData >>= WEAPONFIRECHUNK_MISSILES_BITS;
			}

			specialId = (tempData & WEAPONFIRECHUNK_SPECIALID_MASK);
			tempData >>= WEAPONFIRECHUNK_SPECIALID_BITS;

			specialType = (tempData & WEAPONFIRECHUNK_SPECIALTYPE_MASK);
			tempData >>= WEAPONFIRECHUNK_SPECIALTYPE_BITS;

			switch (specialType) {
				case WEAPONFIRECHUNK_SPECIAL_CAMERADRONE:
					targetId = MIN_CAMERA_DRONE_ID + specialId;
					break;
				default:
					Fatal(specialType, " WeaponFireChunk.unpack: bad specialType ");
			}

			entryAngle = (tempData & WEAPONFIRECHUNK_ENTRYQUAD_MASK);
			break;
		case WEAPONFIRECHUNK_TARGET_LOCATION:
			//-----------------------------------------
			// Must be a Location Target (or a Miss)...
			if (isMissileWeapon) {
				numMissiles = (tempData & WEAPONFIRECHUNK_MISSILES_MASK);
				tempData >>= WEAPONFIRECHUNK_MISSILES_BITS;
			}

			targetCell[1] = (tempData & WEAPONFIRECHUNK_CELLPOS_MASK);
			tempData >>= WEAPONFIRECHUNK_CELLPOS_BITS;
					
			targetCell[0] = (tempData & WEAPONFIRECHUNK_CELLPOS_MASK);
			break;
	}

	//-------------------------
	// Lots'a error checking...
#ifdef DEBUG_WEAPONFIRECHUNK
	//-------------------------
	// Lots'a error checking...
	if ((targetType < 0) || (targetType > 3)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.unpack: bad targetType {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(targetType)).out = '\0');
		Assert(false, targetType, errMsg);
	}
	if ((weaponIndex < 0) || (weaponIndex > 31)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.unpack: bad weaponIndex {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(weaponIndex)).out = '\0');
		Assert(false, weaponIndex, errMsg);
	}
	if ((hitLocation < -1) || (hitLocation >= 12)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.unpack: bad hitLocation {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(hitLocation)).out = '\0');
		Assert(false, hitLocation, errMsg);
	}
	if ((entryAngle < 0) || (entryAngle > 3)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.unpack: bad entryAngle {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(entryAngle)).out = '\0');
		Assert(false, entryAngle, errMsg);
	}
	if ((numMissiles < 0) || (numMissiles > 15)) {
		DebugWeaponFireChunk(this, nullptr, attacker);
		char errMsg[1024];
		(*std::format_to_n(errMsg, sizeof(errMsg) - 1, " WeaponFireChunk.unpack: bad numMissiles {:d} (save wfchunk.dbg file) ", mc2::fmt::as_i32(numMissiles)).out = '\0');
		Assert(false, numMissiles, errMsg);
	}
	if (!hit) {
		bool isStreakMissile = false;
		if (attacker->isMover()) {
			long itemIndex = (static_cast<MoverPtr>(attacker))->numOther + weaponIndex;
			isStreakMissile = MasterComponent::masterList[(static_cast<MoverPtr>(attacker))->inventory[itemIndex].masterID].getWeaponStreak();
			}
		else if (attacker->getObjectClass() == TURRET) {
			//----------------------
			// Attacker is turret...
			isStreakMissile = (static_cast<TurretPtr>(attacker))->isWeaponStreak(weaponIndex);
		}
		if (isStreakMissile) {
			DebugWeaponFireChunk(this, nullptr, attacker);
			Assert(false, 0, " WeaponFireChunk.unpack: streak missile missed (save wfchunk.dbg file) ");
		}
	}
	GameObjectPtr target = nullptr;
	if (targetType == 0 /*WEAPONFIRECHUNK_TARGET_MOVER*/) {
		target = static_cast<GameObjectPtr>(MPlayer->moverRoster[targetId]);
		//----------------------------------------------------------------------------
		// Mover targets could be NULL now, since we free them when they're destroyed.
		//if (target == NULL) {
		//	DebugWeaponFireChunk (this, NULL, attacker);
		//	Assert(false, 0, " WeaponFireChunk.unpack: NULL Mover Target (save wfchunk.dbg file) ");
		//}
		}
	else if (targetType == 1 /*WEAPONFIRECHUNK_TARGET_TERRAIN*/) {
		target = ObjectManager->findByPartId(targetId);
		if (target == nullptr) {
			DebugWeaponFireChunk (this, nullptr, attacker);
			Assert(false, 0, " WeaponFireChunk.unpack: NULL Terrain Target (save wfchunk.dbg file) ");
		}
		}
	else if (targetType == 2 /*WEAPONFIRECHUNK_TARGET_TRAIN*/) {
		target = ObjectManager->findByPartId(targetId);
		if (target == nullptr) {
			DebugWeaponFireChunk (this, nullptr, attacker);
			Assert(false, 0, " WeaponFireChunk.unpack: NULL Special Target (save wfchunk.dbg file) ");
		}
		}
	else if (targetType == 3 /*WEAPONFIRECHUNK_TARGET_LOCATION*/) {
		// Do nothing...
	}
#endif
}

//---------------------------------------------------------------------------

bool WeaponFireChunk::equalTo (WeaponFireChunkPtr chunk) {

	if (targetType != chunk->targetType) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (targetId != chunk->targetId) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (targetCell[0] != chunk->targetCell[0]) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (targetCell[1] != chunk->targetCell[1]) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (specialType != chunk->specialType) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (specialId != chunk->specialId) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (weaponIndex != chunk->weaponIndex) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (hit != chunk->hit) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (entryAngle != chunk->entryAngle) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (numMissiles != chunk->numMissiles) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	if (hitLocation != chunk->hitLocation) {
		DebugWeaponFireChunk(this, chunk, nullptr);
		return(false);
	}

	return(true);
}
