// Turret: Save, Load and CopyTo.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "turret_internal.h"


//***************************************************************************
#include "save_struct_zero.h"
#include "turret_value_codec.h"
void Turret::Save (PacketFilePtr file, long packetNum)
{
	MC2_SAVE_STRUCT(TurretData, data);
	CopyTo(&data);

	//PacketNum incremented in ObjectManager!!
	auto bytes = mc2::save::encodeTaggedRecord(mc2::save::TurretRecord{data}, mc2::save::turretTag);
	if (bytes.empty()) Fatal(0, "Invalid turret ObjectSlot");
	file->writePacket(packetNum, bytes.data(), static_cast<unsigned int>(bytes.size()), STORAGE_TYPE_ZLIB);
}

//***************************************************************************
void Turret::CopyTo (TurretData *data)
{																	   
	data->teamId = teamId;
	data->turretRotation = turretRotation;
	data->didReveal = didReveal;
	data->targetWID = targetWID;
	memcpy(data->readyTime,readyTime,sizeof(float) * MAX_TURRET_WEAPONS);
	memcpy(data->lastFireTime,lastFireTime,sizeof(float) * MAX_TURRET_WEAPONS);
	data->minRange = minRange;
	data->maxRange = maxRange;
	data->numFunctionalWeapons = numFunctionalWeapons;

	data->idleWait = idleWait;
	data->idlePosition = idlePosition;
	data->oldPosition = oldPosition;
	data->parentId = parentId;
	data->parent = parent;
	data->currentWeaponNode = currentWeaponNode;

	TerrainObject::CopyTo(data);	// position, damage, cells: everything below the turret's own fields
}

//---------------------------------------------------------------------------
void Turret::Load (TurretData *data)
{
	TerrainObject::Load(data);	// first: it restores the object and allocates its cells

	// A restored turret can consult team relations before its first targeting pass.
	teamId = data->teamId >= 0 && data->teamId < MAX_TEAMS ? data->teamId : -1;
	turretRotation = data->turretRotation;

	//Always FALSE on a load because we need to recalc the matrices to insure good LOS!!
	didReveal = false;

	targetWID = data->targetWID;
	memcpy(readyTime,data->readyTime,sizeof(float) * MAX_TURRET_WEAPONS);
	memcpy(lastFireTime,data->lastFireTime,sizeof(float) * MAX_TURRET_WEAPONS);
	minRange = data->minRange;
	maxRange = data->maxRange;
	numFunctionalWeapons = data->numFunctionalWeapons;

	idleWait = data->idleWait;
	idlePosition = data->idlePosition;
	oldPosition = data->oldPosition;
	parentId = data->parentId;
	parent = data->parent;
	currentWeaponNode = data->currentWeaponNode;
}
