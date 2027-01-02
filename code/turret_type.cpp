// Turret: TurretType creation, destroy and data-file load.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "turret_internal.h"

static inline bool validWeaponMasterId (long id) {
	return id >= 0 && id < MasterComponent::numComponents;
}

//***************************************************************************
// TURRET TYPE class
//***************************************************************************

GameObjectPtr TurretType::createInstance (void) {

	TurretPtr newTurret = new Turret;
	if (!newTurret)
		return(nullptr);

	newTurret->init(true, this);

	return(newTurret);
}

//---------------------------------------------------------------------------

void TurretType::destroy (void) 
{
	ObjectType::destroy();
}
		
//---------------------------------------------------------------------------

long TurretType::init (FilePtr objFile, unsigned long fileSize) {

	long result = 0;
	
	FitIniFile bldgFile;
	result = bldgFile.open(objFile, fileSize);
	if (result != NO_ERR)
		return(result);
	
	//------------------------------------------------------------------
	// Read in the data needed for the TreeBuilding
	result = bldgFile.seekBlock("TurretData");
	if (result != NO_ERR)
		return(result);

	result = bldgFile.readIdFloat("LOSFactor",LOSFactor);
	if (result != NO_ERR)
		LOSFactor = 1.0f;
		
 	unsigned long dmgLevel;
	result = bldgFile.readIdULong("DmgLevel",dmgLevel);
	if (result != NO_ERR)
		return(result);
	damageLevel = static_cast<float>(dmgLevel);

	result = bldgFile.readIdULong("BlownEffectId",blownEffectId);
	if (result != NO_ERR)
		blownEffectId = -1;
		
	result = bldgFile.readIdULong("NormalEffectId",normalEffectId);
	if (result != NO_ERR)
		normalEffectId = -1;
		
	result = bldgFile.readIdULong("DamageEffectId",damageEffectId);
	if (result != NO_ERR)
		damageEffectId = -1;

	result = bldgFile.readIdFloat("ExplosionRadius",explRad);
	if (result != NO_ERR)
		explRad = 0.0;
		
	result = bldgFile.readIdFloat("ExplosionDamage",explDmg);
	if (result != NO_ERR)
		explDmg = 0.0;

	result = bldgFile.readIdFloat("Tonnage", baseTonnage);
	if (result != NO_ERR)
		baseTonnage = 20;
	
	result = bldgFile.readIdFloat("AttackRadius", engageRadius);
	if (result != NO_ERR)
		return result;
		
	result = bldgFile.readIdFloat("MaxTurretYawRate", turretYawRate);
	if (result != NO_ERR)
		return result;
		
	result = bldgFile.readIdLong("WeaponType", weaponMasterId[0]);
	if (result != NO_ERR)
		return(result);
	if (!validWeaponMasterId(weaponMasterId[0]))
		weaponMasterId[0] = -1;

	//SPOTLIGHTS!!!!
	if (weaponMasterId[0] != -1)
		punch = MasterComponent::masterList[weaponMasterId[0]].getCV();
	else
		punch = 0.0f;
		
	result = bldgFile.readIdLong("WeaponType1", weaponMasterId[1]);
	if (result != NO_ERR || !validWeaponMasterId(weaponMasterId[1]))
		weaponMasterId[1] = -1;
	else if (weaponMasterId[1] != -1)
		punch += MasterComponent::masterList[weaponMasterId[1]].getCV();

	result = bldgFile.readIdLong("WeaponType2", weaponMasterId[2]);
	if (result != NO_ERR || !validWeaponMasterId(weaponMasterId[2]))
		weaponMasterId[2] = -1;
	else if (weaponMasterId[2] != -1)
		punch += MasterComponent::masterList[weaponMasterId[2]].getCV();
	
	result = bldgFile.readIdLong("WeaponType3", weaponMasterId[3]);
	if (result != NO_ERR || !validWeaponMasterId(weaponMasterId[3]))
		weaponMasterId[3] = -1;
	else if (weaponMasterId[3] != -1)
		punch += MasterComponent::masterList[weaponMasterId[3]].getCV();

	result = bldgFile.readIdLong("PilotSkill", pilotSkill);
	if (result != NO_ERR)
		return(result);
		
	result = bldgFile.readIdFloat("LittleExtent",littleExtent);
	if (result != NO_ERR)
		littleExtent = 20.0;

	result = bldgFile.readIdLong ("BuildingName", turretTypeName);
	if (result != NO_ERR)
		turretTypeName = IDS_TRTOBJ_NAME;

	result = bldgFile.readIdLong( "BuildingDescription", buildingDescriptionID );
		if ( result != NO_ERR )
			buildingDescriptionID = -1;

	//------------------------------------------------------------------
	// Initialize the base object Type from the current file.
	result = ObjectType::init(&bldgFile);
	return(result);
}
