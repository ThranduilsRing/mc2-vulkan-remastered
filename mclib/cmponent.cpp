//******************************************************************************************
//
//	cmponent.cp - This file contains the Component Class
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//******************************************************************************************
#ifndef CMPONENT_H
#include"cmponent.h"
#endif

#include "mc2_czstring.h"
#include <new>
#include "component_rules.h"
#include "compbas_changes.h"
#include "unit_display_name.h"
#include "../GameOS/gameos/utils/mc2log.h"

#ifndef HEAP_H
#include"heap.h"
#endif

#include "platform_str.h" // case-independent range names
#include"utilities.h"
//******************************************************************************************

const char* ComponentFormString [] = {
	"Simple",
	"Cockpit",
	"Sensors",
	"Actuator",
	"Engine",
	"HeatSink",
	"Weapon",
	"EnergyWeapon",
	"BallisticWeapon",
	"MissileWeapon",
	"Ammo",
	"JumpJet",
	"Case",
	"LifeSupport",
	"Gyroscope",
	"PowerAmplifier",
	"ECM",
	"Probe",
	"Jammer",
	"Bulk",
    nullptr
};

const char* WeaponRangeString[] = {
	"short",
	"medium",
	"long"
};

MasterComponentPtr		MasterComponent::masterList = nullptr;
long					MasterComponent::numComponents = 0;
long					MasterComponent::armActuatorID = 4;
long					MasterComponent::legActuatorID = 5;
long					MasterComponent::clanAntiMissileSystemID = 115;
long					MasterComponent::innerSphereAntiMissileSystemID = 106;

constexpr int COMPONENT_NAME_START = 32000;
constexpr int COMPONENT_ABBR_START = 33000;
//******************************************************************************************
// MASTER COMPONENT routines
//******************************************************************************************



//******************************************************************************************



//******************************************************************************************

void MasterComponent::destroy (void) {
}

//******************************************************************************************
long MasterComponent::initEXCEL (char* dataLine, float baseSensorRange) {

	//----------------------------------------------------------
	// Component data was read in, so parse it. First, parse the
	// fields common to all components...
	const int rowFields = mc2::components::countRowFields(dataLine ? std::string_view(dataLine) : std::string_view());
	char* field = strtok(dataLine, ",");

	mc2::components::MissileRow missile{1, 1};

	health = 1;

	const std::optional<long> parsedId = mc2::components::parseMasterId(field ? std::string_view(field) : std::string_view());
	if (!parsedId)
		return(-1);
	masterID = *parsedId;

	cLoadString(COMPONENT_NAME_START+masterID,name,MAXLEN_COMPONENT_NAME);
	cLoadString(COMPONENT_ABBR_START+masterID,abbreviation,MAXLEN_COMPONENT_ABBREV);
	
	if (rowFields < mc2::components::kRowFieldsThroughForm)
		return(-1);
	field = strtok(nullptr, ",");
	long formIndex;
	for (formIndex = 0; ComponentFormString[formIndex] != nullptr; formIndex++)
		if (strcmp(field, ComponentFormString[formIndex]) == 0)
			break;
	if (ComponentFormString[formIndex] == nullptr)
		return(-1);

	if (strcmp(field, "undefined") == 0) {
		masterID = -1;
		return(NO_ERR);
	}

	form = static_cast<ComponentFormType>(formIndex);
	
	// A row that stops before the range column would hand strtok's null to atof/atoi/strcmp below.
	if (rowFields < mc2::components::kRowFieldsThroughRange)
		return(-1);

	field = strtok(nullptr, ","); // authored component name, independent of localized strings
	missile = mc2::components::missileRow(field);
	// A mod row keeps its master ID's stock slot, which the stock table never filled: the name is the author's.
	if ( field && !mc2::names::usable( name ) && mc2::names::usable( field ) )
	{
		strncpy(name, field, MAXLEN_COMPONENT_NAME - 1);
		name[MAXLEN_COMPONENT_NAME - 1] = '\0';
	}
	// HUD weapon lists print the abbreviation: when its slot is a placeholder too, show the name.
	if ( !mc2::names::usable( abbreviation ) )
	{
		strncpy(abbreviation, mc2::names::usable( name ) ? name : "", MAXLEN_COMPONENT_ABBREV - 1);
		abbreviation[MAXLEN_COMPONENT_ABBREV - 1] = '\0';
	}

	field = strtok(nullptr, ",");
	size = atof(field);

	field = strtok(nullptr, ",");
	float recycleTime = atof(field);
	
	field = strtok(nullptr, ",");
	float heat = atof(field);

	field = strtok(nullptr, ","); 
	tonnage = atof( field );

	field = strtok(nullptr, ",");
	float damage = atof(field);

	field = strtok(nullptr, ",");
	CV = atof(field);
	
	field = strtok(nullptr, ",");
	resourcePoints = atoi(field);
	
	field = strtok(nullptr, ",");
	unsigned char rangeType = 255;
	if (strcmp(field, "0") != 0) {
		if (S_stricmp(field, WeaponRangeString[WEAPON_RANGE_SHORT]) == 0)
			rangeType = WEAPON_RANGE_SHORT;
		else if (S_stricmp(field, WeaponRangeString[WEAPON_RANGE_MEDIUM]) == 0)
			rangeType = WEAPON_RANGE_MEDIUM;
		else if (S_stricmp(field, WeaponRangeString[WEAPON_RANGE_LONG]) == 0)
			rangeType = WEAPON_RANGE_LONG;
		else
			Fatal(0, " MasterComponent.initEXCEL: bad weapon range type in compbase ");
	}

	field = strtok(nullptr, ",");
	for (char & location : criticalSpacesReq) 
	{
		if ( field )
		{
			if (strcmp(field, "No") == 0)
				location = -1;
			else if (strcmp(field, "Yes") == 0)
				location = 0;
			else
				location = atoi(field);
		}
			field = strtok(nullptr, ",");

	}

	WeaponAmmoType ammoType = WEAPON_AMMO_NONE;
	if ( field )
	{
		if (strcmp(field, "1") == 0)
			ammoType = WEAPON_AMMO_LIMITED;
		else if (strcmp(field, "SRM") == 0)
			ammoType = WEAPON_AMMO_SRM;
		else if (strcmp(field, "LRM") == 0)
			ammoType = WEAPON_AMMO_LRM;
		else if (strcmp(field, "ST") == 0)
			ammoType = WEAPON_AMMO_ST;
	}

	field = strtok( nullptr, "," );
	int flags = 0;
	if ( field )
		flags = atoi(field);
	
	field = strtok(nullptr, ",");
	int specialEffect = 0;
	if ( field )
		specialEffect = static_cast<char>(atoi(field));
	
	field = strtok(nullptr, ",");
	int ammoMasterId = 0;
	if ( field )
		ammoMasterId = static_cast<char>(atoi(field));
	
	switch (form) {
		case COMPONENT_FORM_SIMPLE:
			//----------------------
			// No additional data...
			break;
		case COMPONENT_FORM_COCKPIT:
			break;
		case COMPONENT_FORM_SENSOR:
			stats.sensor.range = damage * baseSensorRange;
			break;
		case COMPONENT_FORM_ECM:
			stats.ecm.effect = damage;
			field = strtok(nullptr, ",");
			stats.ecm.range = recycleTime;
			break;
		case COMPONENT_FORM_JAMMER:
			stats.jammer.effect = damage;
			break;
		case COMPONENT_FORM_PROBE:
			stats.probe.effect = damage;
			break;
		case COMPONENT_FORM_ACTUATOR:
			break;
		case COMPONENT_FORM_ENGINE:
			stats.engine.rating = 0;
			break;
		case COMPONENT_FORM_HEATSINK:
			stats.heatsink.dissipation = damage;
			break;
		case COMPONENT_FORM_WEAPON_ENERGY:
		case COMPONENT_FORM_WEAPON_MISSILE:
		case COMPONENT_FORM_WEAPON_BALLISTIC:
			stats.weapon.damage = damage;
			stats.weapon.recycleTime = recycleTime;
			stats.weapon.heat = heat;
			stats.weapon.ammoAmount = 1;
			stats.weapon.ammoType = static_cast<unsigned char>(ammoType);
			stats.weapon.range = rangeType;
			stats.weapon.specialEffect = specialEffect;
			stats.weapon.ammoMasterId = ammoMasterId;
			stats.weapon.flags = flags | (ammoType == WEAPON_AMMO_ST ? WEAPON_FLAG_STREAK : 0);
			if (form == COMPONENT_FORM_WEAPON_MISSILE && mc2::components::defensive(damage, rangeType)) {
				stats.weapon.flags |= 16; // defensive, inferred from existing damage/range data
				stats.weapon.range = WEAPON_RANGE_SHORT; // valid index for inventory bookkeeping
			}
			stats.weapon.ammoAmount = missile.ammoAmount;
			stats.weapon.rackSize = form == COMPONENT_FORM_WEAPON_MISSILE ? missile.rackSize : 1;
			break;
		case COMPONENT_FORM_AMMO:
			stats.ammo.ammoPerTon = recycleTime;
			stats.ammo.explosiveDamage = damage;
			break;
		case COMPONENT_FORM_JUMPJET:
			stats.jumpjet.rangeMod = damage;
			break;
		case COMPONENT_FORM_CASE:
			break;
		case COMPONENT_FORM_LIFESUPPORT:
			break;
		case COMPONENT_FORM_GYROSCOPE:
			break;
		case COMPONENT_FORM_POWER_AMPLIFIER:
			break;
		case COMPONENT_FORM_BULK:
			stats.weapon.damage = damage > 0.0f ? damage : 32.0f;
			break;
		default:
			return(-2);
	}

	return(NO_ERR);
}

//---------------------------------------------------------------------------

bool MasterComponent::isOffensiveWeapon (void) {

	//----------------------------------------------------------------------
	// For now, we have just one defensive weapon--the anti-missile system.
	// So, we can pretty much special-case this routine. If we add others,
	// we will want to specify DEFENSIVE/OFFENSIVE for each weapon, and then
	// check against this field...
	return !isDefensiveWeapon();
}

//---------------------------------------------------------------------------

bool MasterComponent::isDefensiveWeapon (void) {

	//----------------------------------------------------------------------
	// For now, we have just one defensive weapon--the anti-missile system.
	// So, we can pretty much special-case this routine. If we add others,
	// we will want to specify DEFENSIVE/OFFENSIVE for each weapon, and then
	// check against this field...
	return form == COMPONENT_FORM_WEAPON_MISSILE &&
		(stats.weapon.flags & 16) != 0;
}

//---------------------------------------------------------------------------

std::vector<mc2::components::CompbasChange> mc2::components::loadCompbasChanges(std::string_view table) {
	const std::string path = std::string(table.substr(0, table.find_last_of("/\\") + 1)) + "compbas_changes.csv";
	File file;
	if (!fileExists(path.c_str()) || file.open(path.c_str()) != NO_ERR)
		return {};
	std::string text(file.getLength(), '\0');
	file.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size()));
	return parseCompbasChanges(text);
}

void mc2::components::logCompbasChanges(const std::vector<CompbasChange>& changes) {
	long done = 0;
	for (const CompbasChange& c : changes) {
		done += c.done;
		if (!c.done)
			MC2_LOG(Io, Warn, "compbas_changes.csv: part {} column {} skipped, the table in use has no such part or column", c.id, c.column);
	}
	if (!changes.empty())
		MC2_LOG(Io, Info, "compbas_changes.csv: {} of {} cells of the parts table changed", done, changes.size());
}

long MasterComponent::loadMasterList (mc2::czstring fileName, long listSize, float baseSensorRange) {

	freeMasterList();

	numComponents = listSize;
	masterList = static_cast<MasterComponentPtr>(std::malloc(sizeof(MasterComponent) * numComponents));
	// The table loaders set only the fields the data names; the rest (disableLevel, which getInventoryDamage is compared with on every component hit,
	// among them) must not be whatever the heap block held: the same hit disabled a component in one run and not in the next (mc2_24 frame 3193).
	memset(masterList, 0, sizeof(MasterComponent) * numComponents);

	for (long curComponent = 0; curComponent < numComponents; curComponent++)
		::new (static_cast<void*>(&masterList[curComponent])) MasterComponent;

	armActuatorID = -1;
	legActuatorID = -1;
	clanAntiMissileSystemID = -1;
	innerSphereAntiMissileSystemID = -1;

	//-----------------------------------------------------------------
	// All components are in one data file. Open it up, and read in the
	// comma-delimited data...
	File componentFile;
	long result = componentFile.open(fileName);
	if (result != NO_ERR)
		return(result);

	//-----------------------
	// Special Component Data
	char dataLine[512];
	long lineLength;
	

	lineLength = componentFile.readLine(reinterpret_cast<MemoryPtr>(dataLine), 511);
	auto changes = mc2::components::loadCompbasChanges(fileName);

	for (long componentNum = 0; componentNum < numComponents; componentNum++) {
		//----------------------------------------
		// Read in the line from the table file...
		lineLength = componentFile.readLine(reinterpret_cast<MemoryPtr>(dataLine), 511);
		if (!lineLength)
			return(-1);
		mc2::components::applyCompbasChanges(changes, dataLine, sizeof(dataLine));

		// EQUIP-ADD-FILL-1 landmine fix: initEXCEL early-returns -1 on an
		// unknown Type token ("undefined" is NOT in ComponentFormString, so the
		// masterID=-1 reset inside initEXCEL is unreachable dead code) WITHOUT
		// resetting masterID/name -- undefined rows kept masterID==ordinal, a
		// string-table name (non-empty on installs with a full string table),
		// and a GARBAGE uninitialized form. Restore the sentinel state
		// (masterID=-1, empty name) on failure so "undefined row" is
		// deterministic for every consumer (registry, ADD fill, debug-state
		// witness). Populated rows untouched.
		if (masterList[componentNum].initEXCEL(dataLine, baseSensorRange) != NO_ERR)
			masterList[componentNum].init();
	}

	componentFile.close();
	mc2::components::logCompbasChanges(changes);

	return(NO_ERR);
}

//---------------------------------------------------------------------------

long MasterComponent::freeMasterList (void) {

	if (masterList) 
	{
		for (long i = 0; i < numComponents; ++i)
			masterList[i].~MasterComponent();
		std::free(masterList);
		masterList = nullptr;
		numComponents = 0;
	}

	return(NO_ERR);
}

//***************************************************************************

