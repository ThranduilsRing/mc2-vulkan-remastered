#define LOGISTICSCOMPONENT_CPP
/*************************************************************************************************\
LogisticsComponent.cpp			: Implementation of the LogisticsComponent component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/
#include"logisticscomponent.h"
#include"logistics_csv.h"
#include<gameos.hpp>
#include"cmponent.h"
#include"component_rules.h"
#include"../mclib/content_error.h"
#include<algorithm>

#include"../res/strings.res.h"
#include"utilities.h"
#include "../GameOS/include/platform_str.h"
#include <utility>
#include <string>
#include <cctype>
#include <algorithm>
#include "component_rules.h"
#include "unit_display_name.h"

bool LogisticsComponent::isAmmo() const
{
	return Type == COMPONENT_FORM_AMMO;
}

bool LogisticsComponent::isElectronics() const
{
	return Type == COMPONENT_FORM_SENSOR || Type == COMPONENT_FORM_ECM || Type == COMPONENT_FORM_PROBE;
}

const char* LogisticsComponent::getIconFileName() const
{
	std::string key = iconFileName ? iconFileName.get() : "";
	for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	if (auto icon = mc2::components::launcherIcon(key)) key = icon;
	if (key.find("xlengine") != key.npos) key = "mcl_mc_heatsink.tga";
	if (key == "mcl_mc_clanlightlbx.tga") key = "mcl_mc_clanultralightautocannon.tga";
	if (auto icon = mc2::components::cookedIcon(key)) return icon->file;
	return iconFileName.get();
}
const char* LogisticsComponent::getPictureFileName() const
{
	if (isElectronics()) return "mcl_mc_heatsink";
	std::string key = pictureFileName ? pictureFileName.get() : "";
	for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	if (auto model = mc2::components::previewModel(key)) return model;
	return pictureFileName.get();
}


bool LogisticsComponent::hasLauncherIcon() const
{
	const char* file = getIconFileName();
	return file && mc2::components::launcherIcon(file);
}

long LogisticsComponent::XICON_FACTOR = 48;
long LogisticsComponent::YICON_FACTOR = 32;
float LogisticsComponent::MAX_HEAT = 20.f;
float LogisticsComponent::MAX_DAMAGE = 15.f;
float LogisticsComponent::MAX_RECYCLE = 10.75f;
float LogisticsComponent::MAX_RANGE = 3.f;


/*char* LogisticsComponent::ComponentFormString[NUM_COMPONENT_FORMS] = 
{
	"Simple",
	"Cockpit",
	"Sensor",
	"Actuator",
	"Engine",
	"HeatSink",
	"Weapon",]
	"EnergyWeapon",
	"BallsticWeapon",
	"MissileWeapon",
	"Ammo",
	"JumpJet",
	"Case",
	"LifeSuport",
	"Gyroscope",
	"PowerAmplifier",
	"ECM",
	"Probe",
	"Jammer",
	"Bulk",
};*/

LogisticsComponent::LogisticsComponent()
{
	name = nullptr;
	ID = -1;
	flavorText = nullptr;		
	iconFileName = nullptr;
	pictureFileName = nullptr;
	iconX = iconY = 0;
	bAvailable = 0;
	recycleTime = 0.f;
	battleRating = 0.f;
}

//-------------------------------------------------------------------------------------------------

LogisticsComponent::~LogisticsComponent()
{
	if ( name )
		name.reset();

	if ( iconFileName )
		iconFileName.reset();

	if ( pictureFileName )
		pictureFileName.reset();
}

std::expected<int, int> LogisticsComponent::init( char* dataLine )
{
	char* line = dataLine;

	char* pLine = line;

	char pBuffer[1025];

	ID = (extractInt( pLine ));

	// the type
	extractString( pLine, pBuffer, 1024 );
    int i = 0;
	for ( ; i < NUM_COMPONENT_FORMS; ++i )
	{
		const int ordering = S_stricmp( pBuffer, ComponentFormString[i] );
		if ( ordering == 0 )
		{
			Type = i;
			break;
		}
	}

	if ( i == NUM_COMPONENT_FORMS )
		return std::unexpected(-1);

	// The author's name: the display name when the row's string-table slot is a placeholder (mod rows).
	char authoredName[1025] = "";
	extractString( pLine, authoredName, sizeof( authoredName ) );

	criticalSize = extractInt( pLine );

	recycleTime = extractFloat( pLine );
	heat = extractFloat( pLine );
	// weight
	weight = extractFloat( pLine );
	damage = extractFloat( pLine );
	// battle rating (feeds the battle value calculator)
	extractString( pLine, pBuffer, 1024 );
	battleRating = static_cast<float>( atof( pBuffer ) );
	// cost
	cost = extractInt( pLine );

	// range
	extractString( pLine, pBuffer, 1024 );
	if ( !isWeapon() )
		rangeType = NO_RANGE;
	else if ( !strcmp( pBuffer, "long" ) )
		rangeType = LONG;
	else if ( !strcmp( pBuffer, "medium" ) )
		rangeType = MEDIUM;
	else
		rangeType = SHORT;

	// skip the seven columns that say where the component may go
	for ( i = 0; i < 7; ++i )
		extractString( pLine, pBuffer, 1024 );

	// Columns 18-21: only the streak marker (19) and the weapon flag bits (20) matter, to the missile volley.
	char streakMark[16] = "";
	char missileFamily[16] = "";
	int weaponFlags = 0;
	for ( i = 0; i < 4; ++i )
	{
		extractString( pLine, pBuffer, 1024 );
		if ( i == 0 ) { strncpy( missileFamily, pBuffer, sizeof( missileFamily ) - 1 ); missileFamily[sizeof( missileFamily ) - 1] = '\0'; }
		if ( i == 1 ) { strncpy( streakMark, pBuffer, sizeof( streakMark ) - 1 ); streakMark[sizeof( streakMark ) - 1] = '\0'; }
		if ( i == 2 ) weaponFlags = atoi( pBuffer );
	}

	Ammo = extractInt( pLine );
	if ( Type == COMPONENT_FORM_WEAPON_MISSILE )
	{
		const int rack = mc2::components::rackSize( authoredName );
		const bool streak = !S_stricmp( streakMark, "ST" ) || ( weaponFlags & WEAPON_FLAG_STREAK );
		missilesOnHit = static_cast<float>( streak ? rack : std::clamp( static_cast<int>( rack / 2.0 + 0.5 ), 1, rack ) );
	}

	// now read in icon info
	extractString( pLine, pBuffer, 1024 );
	if ( *pBuffer && strcmp( pBuffer, "0" ) )
	{
		iconFileName = std::make_unique_for_overwrite<char[]>(strlen( pBuffer ) + 1);
		strcpy( iconFileName.get(), pBuffer );
	}
	else if (isElectronics())
	{
		iconFileName = std::make_unique<char[]>(sizeof("mcl_mc_heatsink.tga"));
		strcpy(iconFileName.get(), "mcl_mc_heatsink.tga");
	}
	else if ( !isWeapon() )
		return std::unexpected(-1); // fail if no picture (ammo and removed rows are left out on purpose)
	else
	{
		// A weapon without a picture stays in the table, or every mech that carries it loses it without a word.
		// The stand-in is a picture of the same family; a family without one gets the generic picture.
		const char* standIn = mc2::components::standInIcon( missileFamily, Type == COMPONENT_FORM_WEAPON_ENERGY, Type == COMPONENT_FORM_WEAPON_BALLISTIC );
		iconFileName = std::make_unique_for_overwrite<char[]>(strlen( standIn ) + 1);
		strcpy( iconFileName.get(), standIn );
		standInIcon = true;
		mc2::content::error( mc2::content::Kind::WeaponAmmo, "compbas.csv", std::string( "part " ) + std::to_string( ID ) + " " + authoredName + " has no picture; shown with " + standIn );
	}

	extractString( pLine, pBuffer, 1024 );
	if ( *pBuffer )
	{
		pictureFileName = std::make_unique_for_overwrite<char[]>(strlen( pBuffer ) + 1);	//Forgot the NULL all over the place did we?
		strcpy( pictureFileName.get(), pBuffer );
	}
	else if ( standInIcon )
	{
		const size_t n = strlen( iconFileName.get() ) - 4;	// the stand-in's name without ".tga"
		pictureFileName = std::make_unique_for_overwrite<char[]>(n + 1);
		memcpy( pictureFileName.get(), iconFileName.get(), n );
		pictureFileName[n] = '\0';
	}

	stringID = extractInt( pLine );
	helpStringID = extractInt( pLine );
	iconX = extractInt( pLine );
	iconY = extractInt( pLine );
	if (isElectronics() && (iconX <= 0 || iconY <= 0)) {
		iconX = 1;
		iconY = std::max(1, criticalSize);
	}
	
	char nameBuffer[256];
	cLoadString( stringID, nameBuffer, 256 );

	const std::string displayName = mc2::names::resolve( nameBuffer, authoredName, "", "" );
	name = std::make_unique_for_overwrite<char[]>(displayName.length() + 1);
	flavorText = name.get();		//Lets not forget the NULL!!!
	strcpy( name.get(), displayName.c_str() );

	if ( ID == -1 )
		return std::unexpected(-1);
	return ID;
}

// LOGISTICS-CSV-TOKENIZER-FIX-1: bodies delegate to the shared, hardened
// tokenizer in code/logistics_csv.h (fixes the past-NUL cursor walk on malformed
// rows; behavior-preserving on well-formed compbas.csv). The same header is
// exercised game-free by tools/logistics_csv_harness/. Member signatures kept so
// every call site in init() is unchanged.
int LogisticsComponent::extractString( char*& pFileLine, char* pBuffer, int bufferLength )
{
	return logistics_csv::extractField( pFileLine, pBuffer, bufferLength );
}

int LogisticsComponent::extractInt( char*& pFileLine )
{
	return logistics_csv::extractInt( pFileLine );
}

float LogisticsComponent::extractFloat( char*& pFileLine )
{
	return logistics_csv::extractFloat( pFileLine );
}

// EQUIP-ADD-FILL-1: overwrite the string-table-sourced name with the def's
// DisplayName. name/flavorText alias ONE allocation (init() invariant) -- both
// are re-pointed here and the dtor frees `name` only, exactly as after init().
void LogisticsComponent::setDisplayName( mc2::czstring n )
{
	if ( !n )
		n = "";
	if ( name )
		name.reset();
	name = std::make_unique_for_overwrite<char[]>(strlen( n ) + 1);
	flavorText = name.get();
	strcpy( name.get(), n );
}

bool LogisticsComponent::compare( LogisticsComponent* second, int type )
{
	switch( type )
	{
		case std::to_underlying(SORT_ORDERS::DAMAGE):
			return second->damage > damage;
			break;
		case std::to_underlying(SORT_ORDERS::WEIGHT):
			return second->weight > damage;
			break;
		case std::to_underlying(SORT_ORDERS::HEAT):
			return second->heat > heat;
			break;
		case std::to_underlying(SORT_ORDERS::NAME):
			return S_stricmp( name.get(), second->name.get() ) > 0;
			break;
		case std::to_underlying(SORT_ORDERS::RANGE):
			return second->damage > damage;
			break;

	}

	return 0;
}

bool LogisticsComponent::isWeapon()
{
	return Type ==	COMPONENT_FORM_WEAPON ||
		Type == COMPONENT_FORM_WEAPON_ENERGY ||
		Type == COMPONENT_FORM_WEAPON_BALLISTIC ||
		Type == COMPONENT_FORM_WEAPON_MISSILE;

}


//*************************************************************************************************
// end of file ( LogisticsComponent.cpp )
