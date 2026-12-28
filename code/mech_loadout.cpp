// BattleMech: loadout build: BattleMech::init(variant) and resetComponents.
// Declared in the class headers; shared names in mech_internal.h.
#include "mech_load_bounds.h"
#include "mech_internal.h"
#include "content_error.h"
#include "Gates/gate.h"
#include "mc2fmt.h"
#include "bounded_text.h"
#include "package_chassis.h"
#include "component_rules.h"
#include "mech_location_table.h"
#include "unit_display_name.h"
#include <cstring>
#include "unit_name_slot.h"
#include <optional>
#include <tracy/Tracy.hpp>
#include "armor_alloc.h"
#include "../GameOS/gameos/load_scope.h"


constexpr float ARMOR_POINTS_PER_NEWARMOR = 32.0f;
constexpr float ARMOR_HEAD_PERCENT = mc2::armor::shares[0];
constexpr float ARMOR_CTORSO_PERCENT = mc2::armor::shares[1];
constexpr float ARMOR_RTORSO_PERCENT = mc2::armor::shares[3];
constexpr float ARMOR_LTORSO_PERCENT = mc2::armor::shares[2];
constexpr float ARMOR_LARM_PERCENT = mc2::armor::shares[4];
constexpr float ARMOR_RARM_PERCENT = mc2::armor::shares[5];
constexpr float ARMOR_LLEG_PERCENT = mc2::armor::shares[6];
constexpr float ARMOR_RLEG_PERCENT = mc2::armor::shares[7];
constexpr float ARMOR_RCTORSO_PERCENT = mc2::armor::shares[8];
constexpr float ARMOR_RLTORSO_PERCENT = mc2::armor::shares[9];
constexpr float ARMOR_RRTORSO_PERCENT = mc2::armor::shares[10];

// LOADOUT-EQUIPMENT-ID-ALIAS-1 (equipment arc, engine slice E5).
// ADDITIVE string-id branch beside the legacy numeric MasterID column. The stock
// loadout parse fills inventory[].masterID from a positional numeric CSV column
// (readUChar(row, 5, masterID)). This helper adds an OPTIONAL string-id token:
// gate-ON, it reads an `EquipmentId` string from an out-of-band column of the
// SAME row; if present and it resolves through the EquipmentRegistry to a legacy
// ordinal in the existing 0..254 space, that becomes the masterID. Otherwise the
// caller keeps the already-read legacy numeric masterID UNCHANGED.
// This is NOT a parser rewrite: the legacy readUChar path runs first and is the
// default; this only OVERRIDES masterID when a string-id token is present AND the
// gate is ON. Stock CSVs carry no such column -> readString errors -> no override
// -> byte-identical. No widen (rejects ids >=255), no firing change.
// The optional token lives in a high, stock-unused column so a stock loadout row
// never accidentally supplies one.
inline constexpr int kEquipmentIdCsvColumn = 40;

// If gate-ON and the row carries an optional EquipmentId string token that
// resolves to a legacy ordinal in the existing 8-bit space, return that ordinal
// (0..254). Otherwise no override: the caller keeps the legacy masterID.
static std::optional<int> resolveOptionalEquipmentIdColumn(CSVFile* mechFile, long row)
{
	if (!mc2UnitProfileDataEnabled())
		return std::nullopt;           // gate OFF -> legacy path only (parity)

	char refBuf[64] = {0};
	// Out-of-band column: stock rows have no data here -> readString != NO_ERR.
	if (mechFile->readString(row, kEquipmentIdCsvColumn, refBuf, sizeof(refBuf) - 1) != NO_ERR)
		return std::nullopt;           // no token -> legacy path
	if (refBuf[0] == '\0' || std::strchr(refBuf, ' '))
		return std::nullopt;           // empty, or comment text (MC2X-CVE-G kraken.csv row 379): an id has no space

	// MODDER-FIRST-ERROR-SURFACE-1: context for both warnings — WHICH csv file,
	// WHICH row, WHICH field, and the fallback taken. getFilename() is the loadout
	// CSV being parsed (mods override it whole-file, so the winning path IS the
	// modder's file).
	auto idAliasContext = [&](std::string_view msg, std::string_view expected) -> std::string {
		char fieldBuf[48];
		(*std::format_to_n(fieldBuf, (sizeof(fieldBuf)) - 1, "EquipmentId (csv col {:d}, row {:d})",
		              mc2::fmt::as_i32(static_cast<int>(kEquipmentIdCsvColumn)), mc2::fmt::as_i32(row)).out = '\0');
		ModderFinding f;
		f.message  = msg;
		f.file     = mechFile->getFilename() ? mechFile->getFilename() : "";
		f.id       = refBuf;
		f.field    = fieldBuf;
		f.expected = expected;
		f.fallback = "legacy numeric masterID for this row";
		return formatModderFinding(f);
	};

	int resolved = resolveLoadoutEquipmentRef(getEquipmentRegistry(), refBuf);
	if (resolved == kEquipmentRefNeedsWiden) {
		printf("[EQUIP-IDALIAS] WARNING: %s\n",
		       idAliasContext("equipment ref resolves to an id >=255 (future-widen, E4) -- keeping legacy masterID",
		                      "an equipment id resolving to a legacy ordinal 0..254").c_str());
		return std::nullopt;
	}
	if (resolved == kEquipmentRefNotFound) {
		printf("[EQUIP-IDALIAS] WARNING: %s\n",
		       idAliasContext("unknown equipment ref -- keeping legacy masterID",
		                      "a qualified id present in the equipment registry (is the owning mod loaded?)").c_str());
		return std::nullopt;
	}
	return resolved;                  // 0..254: override the legacy masterID
}

// BT2018-FIRST-CLASS P7: the out-of-band hardpoint token a package chassis CSV carries per
// weapon row (tools/bt2018_mechs/compile.py HARDPOINT_CSV_COLUMN). 0 for stock chassis.
inline constexpr int kPackageHardpointCsvColumn = 41;
static unsigned int packageHardpointFromCsv(const BattleMech* mech, CSVFile* mechFile, long row)
{
	if (!mech->isPackageChassis())
		return 0u;
	char token[64] = {0};
	if (mechFile->readString(row, kPackageHardpointCsvColumn, token, sizeof(token) - 1) != NO_ERR || !token[0])
		return 0u;
	return mc2pkg::hardpointKey(token);
}

long BattleMech::init (DWORD variantNum)
{
	const char* chassis = getObjectType()->getAppearanceTypeName();
	return initFromChassis(variantNum, chassis ? chassis : "");
}

// Only a type whose own init never ran (dynamics still BASE) is read here: a pak type may carry another chassis' rows (packet 18 Catapult names "menshen"),
// and reading the file for every mech would change stock missions.
void BattleMech::readStandInTypeRows(CSVFilePtr chassisFile)
{
	if (dynamics.type != DYNAMICS_BASE)
		return;
	dynamics.setType(DYNAMICS_MECH);
	dynamics.init(chassisFile);
	for (long curLocation = 0; curLocation < NUM_BODY_LOCATIONS; curLocation++)
	{
		unsigned char structure = 0;
		chassisFile->readUChar(17, stupidNewSageColumns[curLocation], structure);   // the row BattleMechType::init reads on the pak path
		body[curLocation].maxInternalStructure = structure;
	}
}

long BattleMech::initFromChassis(DWORD variantNum, std::string_view chassis)
{
	ZoneScopedN("BattleMech::init(variantNum)");
	CSVFile mechFile;
	
	FullPathFileName csvName;
	const std::string chassisName(chassis);
	csvName.init(objectPath, chassisName.c_str(), ".csv");

	variantID = variantNum;
	chassisStem = namesOtherChassis(chassisName) ? chassisName : std::string();
	
	long result = mechFile.open(csvName);
	if (result != NO_ERR)
	{
		mechFile.close();
		return result;
	}

	// CSV file open.  Variant Num controls offsets to data in the file.	
	// Same rules as before,  Rows start at one.  Columns start at zero.
	char thisMechName[128] = {0};
	mechFile.readString(3,2,thisMechName,127);
	strncpy(name, thisMechName, MAXLEN_MOVER_NAME - 1);
	name[MAXLEN_MOVER_NAME-1] = '\0';

	mechFile.readInt(10,5,chassisBR);
	long chassisHeat = 0;
	mechFile.readLong(4,5,chassisHeat); // same chassis field as LogisticsChassis::init
	chassisHeatPoints = static_cast<int>(std::clamp<long>(chassisHeat, 0, mc2::heat::maxLabPoints));
	heatState = {};
	heatSinkAdjustmentPoints = 0;

	mechFile.readFloat(3,5,tonnage);

	mechFile.readInt(5,2,descID);

	// The string table first, then the MechName above it: a mod row's slot can be a stock placeholder.
	const std::string mechName = mc2::names::resolve( mc2::names::resource( descID ), name, "", "" );
	// descID stays the authored slot (saved); only the label swaps to the name.
	displayDescID = mc2::names::displaySlot( descID, mechName );
	strncpy( thisMechName, mechName.c_str(), 127 );
	thisMechName[127] = '\0';

	char tmp[256];
	cLoadString( IDS_MFDMCH_PRINTSTRING, tmp, 256 );
	mc2::text::formatTruncated( longName, tmp, thisMechName, tonnage );

	mechFile.readInt( 12, 2, iconPictureIndex );

	unsigned char speed;	
	mechFile.readUChar(7,5,speed);
	maxMoveSpeed = static_cast<float>(speed);
	readStandInTypeRows(&mechFile);

	result = mechFile.readString( 23 + ( 97 * variantNum ), 2, variantName, 63 );
	if (result == 1)
	{
		variantName[0] = '\0';
		mc2::content::error(mc2::content::Kind::ObjectType, static_cast<const char*>(csvName), "missing variant; using variant zero");
		variantNum = 0;
		variantID = 0;
		result = mechFile.readString( 23 + ( 97 * variantNum ), 2, variantName, 63 );
		if (result == 1)
		{
			variantName[0] = '\0';
			mc2::content::error(mc2::content::Kind::ObjectType, static_cast<const char*>(csvName), "missing variant zero");
		}
	}
	variantName[63] = '\0';

	status = 0;

	mechFile.readUChar(18,2,armor[MECH_ARMOR_LOCATION_HEAD].maxArmor);

	mechFile.readUChar(18,7,armor[MECH_ARMOR_LOCATION_CTORSO].maxArmor);

	mechFile.readUChar(18,5,armor[MECH_ARMOR_LOCATION_LTORSO].maxArmor);

	mechFile.readUChar(18,6,armor[MECH_ARMOR_LOCATION_RTORSO].maxArmor);
	
	mechFile.readUChar(18,3,armor[MECH_ARMOR_LOCATION_LARM].maxArmor);

	mechFile.readUChar(18,4,armor[MECH_ARMOR_LOCATION_RARM].maxArmor);

	mechFile.readUChar(18,8,armor[MECH_ARMOR_LOCATION_LLEG].maxArmor);

	mechFile.readUChar(18,9,armor[MECH_ARMOR_LOCATION_RLEG].maxArmor);

	mechFile.readUChar(18,12,armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor);

	mechFile.readUChar(18,10,armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor);

	mechFile.readUChar(18,11,armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor);

	armorBaseline.capture(armor);
	hasPendingArmorAllocation = false;
	unsigned char currentArmor;
	mechFile.readUChar(115 + (97 * variantNum),2,currentArmor);
	armor[MECH_ARMOR_LOCATION_HEAD].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),7,currentArmor);
	armor[MECH_ARMOR_LOCATION_CTORSO].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),5,currentArmor);
	armor[MECH_ARMOR_LOCATION_LTORSO].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),6,currentArmor);
	armor[MECH_ARMOR_LOCATION_RTORSO].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),3,currentArmor);
	armor[MECH_ARMOR_LOCATION_LARM].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),4,currentArmor);
	armor[MECH_ARMOR_LOCATION_RARM].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),8,currentArmor);
	armor[MECH_ARMOR_LOCATION_LLEG].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),9,currentArmor);
	armor[MECH_ARMOR_LOCATION_RLEG].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),12,currentArmor);
	armor[MECH_ARMOR_LOCATION_RCTORSO].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),10,currentArmor);
	armor[MECH_ARMOR_LOCATION_RLTORSO].curArmor = currentArmor;

	mechFile.readUChar(115 + (97 * variantNum),11,currentArmor);
	armor[MECH_ARMOR_LOCATION_RRTORSO].curArmor = currentArmor;

	numAntiMissileSystems = numOther = numWeapons = numAmmos = 0;
	numArmorComponents = 0;

	long realItemNum = 0;
    MemSet(ItemLocationToInvLocation, 0xff);

	// sebi: init inventory items to uninitialized. Original mc2 memeory allocator seemed to init all by 0xff which coincidentally
	// marked all inventory items as not valid, our memory allocation does not do this and so there was garbage (0xcd), leading to
	// all items in inventory behind last loaded from file to contain garbage. I wonder how many are such things still present.
	// Before similar issue led to some in-game characters be invisible (salvage aircraft for example)
	for (auto & inventoryElem : inventory)
	{
		inventoryElem.masterID = 0xff;
		inventory[realItemNum].disabled = true;
		// LOADOUT-HARDPOINT-JOIN-1: default the optional logical-hardpoint join key
		// to unset. Stock CSV loadouts carry no hardpoint column, so this stays 0
		// (legacy positional-CSV mount unchanged). A data source may later set it.
		inventoryElem.hardpointId = 0;
	}

	for (long curItem = 0;curItem < MAX_MOVER_INVENTORY_ITEMS;curItem++)
	{
		mechFile.readUChar((26 + (97 * variantNum)) + curItem, 5, inventory[realItemNum].masterID);

		// LOADOUT-EQUIPMENT-ID-ALIAS-1 (E5): ADDITIVE string-id override. Gate-ON,
		// if this row carries an optional EquipmentId="core:<slug>" token that
		// resolves to a legacy ordinal in 0..254, use it; else keep the numeric
		// masterID just read. Stock rows have no token -> no override (parity).
		{
			if (const auto aliasId = resolveOptionalEquipmentIdColumn(&mechFile, (26 + (97 * variantNum)) + curItem))
				inventory[realItemNum].masterID = static_cast<unsigned char>(*aliasId);
		}

		// MECH-INV-IDX-GUARD-1: masterID is read from an untrusted .mdf and used to
		// index MasterComponent::masterList (sized numComponents). A corrupt, modded
		// or truncated file can hold an out-of-range id; normalize it to the empty
		// sentinel (0xff) so the slot is dropped like an unused one instead of
		// indexing masterList out of bounds (the existing 255 check below then skips
		// it). No-op for valid files, where every id is < numComponents.
		if (inventory[realItemNum].masterID != 0xff &&
			static_cast<long>(inventory[realItemNum].masterID) >= MasterComponent::numComponents)
			inventory[realItemNum].masterID = 0xff;

		if (inventory[realItemNum].masterID && (inventory[realItemNum].masterID != 255))
		{
			switch (MasterComponent::masterList[inventory[realItemNum].masterID].getForm()) 
			{
				case COMPONENT_FORM_JUMPJET:
					numJumpJets = 5;
				case COMPONENT_FORM_COCKPIT:
				case COMPONENT_FORM_SENSOR:
				case COMPONENT_FORM_LIFESUPPORT:
				case COMPONENT_FORM_GYROSCOPE:
				case COMPONENT_FORM_POWER_AMPLIFIER:
				case COMPONENT_FORM_ECM:
				case COMPONENT_FORM_PROBE:
				case COMPONENT_FORM_JAMMER:
				case COMPONENT_FORM_CASE:
				case COMPONENT_FORM_ACTUATOR:
				case COMPONENT_FORM_ENGINE:
				case COMPONENT_FORM_HEATSINK:
					numOther++;
					inventory[realItemNum].health = MasterComponent::masterList[inventory[realItemNum].masterID].getHealth();
					inventory[realItemNum].disabled = false;
					inventory[realItemNum].amount = 1;
					inventory[realItemNum].ammoIndex = -1;
					inventory[realItemNum].readyTime = 0.0;
					inventory[realItemNum].bodyLocation = 255;
					ItemLocationToInvLocation[curItem] = realItemNum;
					realItemNum++;
					break;
				
				case COMPONENT_FORM_BULK:		//Special case now.
												//This is an armor component.
												//DO NOT store with other components
												//It becomes a free hit then!!
					numArmorComponents++;
				break;
				
				case COMPONENT_FORM_WEAPON:
				case COMPONENT_FORM_WEAPON_ENERGY:
				case COMPONENT_FORM_WEAPON_BALLISTIC:
				case COMPONENT_FORM_WEAPON_MISSILE:
					//Ignore weapons until second pass
					break;
					
				case COMPONENT_FORM_AMMO:
					//Ignore AMMO until third pass
					break;
			}
		}
	}

	for (long curItem = 0;curItem < MAX_MOVER_INVENTORY_ITEMS;curItem++)
	{
		if (!mc2::mech_load::inventorySlotAvailable(realItemNum))
			break;	// inventory full: this pass writes inventory[realItemNum] before the row is known valid

		mechFile.readUChar((26 + (97 * variantNum)) + curItem, 5, inventory[realItemNum].masterID);

		// LOADOUT-EQUIPMENT-ID-ALIAS-1 (E5): ADDITIVE string-id override (weapons
		// pass). Same rule as the non-weapon pass above -- gate-ON optional
		// EquipmentId token resolves to a legacy ordinal; else legacy numeric id.
		{
			if (const auto aliasId = resolveOptionalEquipmentIdColumn(&mechFile, (26 + (97 * variantNum)) + curItem))
				inventory[realItemNum].masterID = static_cast<unsigned char>(*aliasId);
		}

		// MECH-INV-IDX-GUARD-1: masterID is read from an untrusted .mdf and used to
		// index MasterComponent::masterList (sized numComponents). A corrupt, modded
		// or truncated file can hold an out-of-range id; normalize it to the empty
		// sentinel (0xff) so the slot is dropped like an unused one instead of
		// indexing masterList out of bounds (the existing 255 check below then skips
		// it). No-op for valid files, where every id is < numComponents.
		if (inventory[realItemNum].masterID != 0xff &&
			static_cast<long>(inventory[realItemNum].masterID) >= MasterComponent::numComponents)
			inventory[realItemNum].masterID = 0xff;

		if (inventory[realItemNum].masterID && (inventory[realItemNum].masterID != 255))
		{
			long sourceWeaponType;
			if (MasterComponent::masterList[inventory[realItemNum].masterID].getForm() == COMPONENT_FORM_WEAPON_MISSILE)
				sourceWeaponType = MECH3D_WEAPONTYPE_MISSILE;
			else if (MasterComponent::masterList[inventory[realItemNum].masterID].getForm() == COMPONENT_FORM_WEAPON_BALLISTIC)
				sourceWeaponType = MECH3D_WEAPONTYPE_BALLISTIC;
			else if (MasterComponent::masterList[inventory[realItemNum].masterID].getForm() == COMPONENT_FORM_WEAPON_ENERGY) 
				sourceWeaponType = MECH3D_WEAPONTYPE_ENERGY;
			else
				sourceWeaponType = MECH3D_WEAPONTYPE_ANY;
			
			switch (MasterComponent::masterList[inventory[realItemNum].masterID].getForm()) 
			{
				case COMPONENT_FORM_JUMPJET:
				case COMPONENT_FORM_COCKPIT:
				case COMPONENT_FORM_SENSOR:
				case COMPONENT_FORM_LIFESUPPORT:
				case COMPONENT_FORM_GYROSCOPE:
				case COMPONENT_FORM_POWER_AMPLIFIER:
				case COMPONENT_FORM_ECM:
				case COMPONENT_FORM_PROBE:
				case COMPONENT_FORM_JAMMER:
				case COMPONENT_FORM_BULK:
				case COMPONENT_FORM_CASE:
				case COMPONENT_FORM_ACTUATOR:
				case COMPONENT_FORM_ENGINE:
				case COMPONENT_FORM_HEATSINK:
					break;
				
				case COMPONENT_FORM_WEAPON:
				case COMPONENT_FORM_WEAPON_ENERGY:
				case COMPONENT_FORM_WEAPON_BALLISTIC:
				case COMPONENT_FORM_WEAPON_MISSILE:
					numWeapons++;
								
					inventory[realItemNum].health = MasterComponent::masterList[inventory[realItemNum].masterID].getHealth();
					inventory[realItemNum].disabled = false;
					inventory[realItemNum].amount = 1;
					inventory[realItemNum].ammoIndex = -1;
					// GETWEAPONNODE-HARDPOINT-ADAPTER-1 (Phase-2 slice 4): route the
					// weapon-node mount through the item's declared HardpointId when one
					// resolves to a real model socket; else the legacy least-used
					// round-robin. Stock items carry hardpointId==0 -> always fallback ->
					// byte-identical mount (parity). Returns the same node-index domain.
					// BT2018-FIRST-CLASS P7: a package chassis CSV names each weapon's BT mount in an
					// out-of-band column; stock CSVs have none (hardpointId stays 0).
					inventory[realItemNum].hardpointId = packageHardpointFromCsv(this, &mechFile, (26 + (97 * variantNum)) + curItem);
					inventory[realItemNum].facing = static_cast<unsigned char>(resolveWeaponMountNode(inventory[realItemNum], sourceWeaponType));
					inventory[realItemNum].readyTime = 0.0;
					inventory[realItemNum].bodyLocation = 255;
					inventory[realItemNum].effectiveness = static_cast<short>((MasterComponent::masterList[inventory[realItemNum].masterID].getWeaponDamage() * 10.0 /	// damage over 10 seconds
													 MasterComponent::masterList[inventory[realItemNum].masterID].getWeaponRecycleTime()));
					inventory[realItemNum].effectiveness *= weaponMaxRange(inventory[realItemNum].masterID) / 24;
					ItemLocationToInvLocation[curItem] = realItemNum;
					realItemNum++;
					
					break;
					
				case COMPONENT_FORM_AMMO:
					break;
			}
		}
	}

	for (long curItem = 0;curItem < MAX_MOVER_INVENTORY_ITEMS;curItem++)
	{
		if (!mc2::mech_load::inventorySlotAvailable(realItemNum))
			break;	// inventory full: this pass writes inventory[realItemNum] before the row is known valid

		mechFile.readUChar((26 + (97 * variantNum)) + curItem, 5, inventory[realItemNum].masterID);

		// LOADOUT-EQUIPMENT-ID-ALIAS-1 (E5): same optional EquipmentId override the two earlier passes apply;
		// without it an ammo row whose numeric id is 0 but whose EquipmentId resolves is dropped.
		{
			if (const auto aliasId = resolveOptionalEquipmentIdColumn(&mechFile, (26 + (97 * variantNum)) + curItem))
				inventory[realItemNum].masterID = static_cast<unsigned char>(*aliasId);
		}

		// MECH-INV-IDX-GUARD-1: masterID is read from an untrusted .mdf and used to
		// index MasterComponent::masterList (sized numComponents). A corrupt, modded
		// or truncated file can hold an out-of-range id; normalize it to the empty
		// sentinel (0xff) so the slot is dropped like an unused one instead of
		// indexing masterList out of bounds (the existing 255 check below then skips
		// it). No-op for valid files, where every id is < numComponents.
		if (inventory[realItemNum].masterID != 0xff &&
			static_cast<long>(inventory[realItemNum].masterID) >= MasterComponent::numComponents)
			inventory[realItemNum].masterID = 0xff;

		if (inventory[realItemNum].masterID && (inventory[realItemNum].masterID != 255))
		{
			switch (MasterComponent::masterList[inventory[realItemNum].masterID].getForm()) 
			{
				case COMPONENT_FORM_JUMPJET:
				case COMPONENT_FORM_COCKPIT:
				case COMPONENT_FORM_SENSOR:
				case COMPONENT_FORM_LIFESUPPORT:
				case COMPONENT_FORM_GYROSCOPE:
				case COMPONENT_FORM_POWER_AMPLIFIER:
				case COMPONENT_FORM_ECM:
				case COMPONENT_FORM_PROBE:
				case COMPONENT_FORM_JAMMER:
				case COMPONENT_FORM_BULK:
				case COMPONENT_FORM_CASE:
				case COMPONENT_FORM_ACTUATOR:
				case COMPONENT_FORM_ENGINE:
				case COMPONENT_FORM_HEATSINK:
					break;
				
				case COMPONENT_FORM_WEAPON:
				case COMPONENT_FORM_WEAPON_ENERGY:
				case COMPONENT_FORM_WEAPON_BALLISTIC:
				case COMPONENT_FORM_WEAPON_MISSILE:
					break;
					
				case COMPONENT_FORM_AMMO:
					numAmmos++;
					inventory[realItemNum].health = MasterComponent::masterList[inventory[realItemNum].masterID].getHealth();
					inventory[realItemNum].disabled = false;
					inventory[realItemNum].amount = 1;
					inventory[realItemNum].ammoIndex = -1;
					inventory[realItemNum].readyTime = 0.0;
					inventory[realItemNum].bodyLocation = 255;
		
					// Since the ammo amount in the profile is amount per ton, let's make the
					// amount equal to the number of missiles/bullets/whatever. If it's set
					// to 255, use the default amount per ton as defined in the component
					// table...
					// Ammo per ton is always fully stocked.  I.e. always -1 or 255
					inventory[realItemNum].amount = MasterComponent::masterList[inventory[realItemNum].masterID].getAmmoPerTon();
					inventory[realItemNum].ammoIndex = -1;
					inventory[realItemNum].startAmount = inventory[realItemNum].amount;
					inventory[realItemNum].health = MasterComponent::masterList[inventory[realItemNum].masterID].getHealth();
					inventory[realItemNum].disabled = false;
					inventory[realItemNum].readyTime = 0.0;
					inventory[realItemNum].bodyLocation = 255;

					ItemLocationToInvLocation[curItem] = realItemNum;
					realItemNum++;
					break;
			}
		}
	}

	for (long curLocation = 0; curLocation < NUM_MECH_BODY_LOCATIONS; curLocation++) 
	{
		body[curLocation].CASE = true;	//ALL MC2 Mechs have CASE everywhere.

		unsigned char internalStructure;
		mechFile.readUChar(114 + (97 * variantNum), stupidNewSageColumns[curLocation], internalStructure);
		body[curLocation].curInternalStructure = internalStructure;

		float damageLevel = (body[curLocation].maxInternalStructure > 0 ? static_cast<float>(body[curLocation].curInternalStructure) / body[curLocation].maxInternalStructure : 0.0f);

		if (damageLevel <= 0.0)
			body[curLocation].damageState = IS_DAMAGE_DESTROYED;
		else if (damageLevel <= 0.5)
			body[curLocation].damageState = IS_DAMAGE_PARTIAL;
		else
			body[curLocation].damageState = IS_DAMAGE_NONE;

		long numSpaces = NumLocationCriticalSpaces[curLocation];

		body[curLocation].totalSpaces = 0;

		for (long curSpace = 0; curSpace < numSpaces; curSpace++)
		{
			unsigned char spaceData;
			mechFile.readUChar((102 + (97*variantNum))+curSpace,stupidNewSageColumns[curLocation], spaceData);

			// MECH-INV-IDX-GUARD-1: spaceData is a raw .mdf byte (0-255) used to
			// index ItemLocationToInvLocation[MAX_MOVER_INVENTORY_ITEMS]. A corrupt
			// or out-of-range value (incl. the 0xff empty marker) would read past
			// the array. Mirror the guarded sibling path below ("sebi" guard at the
			// logistics read): treat out-of-range as an empty crit space.
			if (spaceData >= MAX_MOVER_INVENTORY_ITEMS)
			{
				body[curLocation].criticalSpaces[curSpace].inventoryID = 0xff;
				body[curLocation].criticalSpaces[curSpace].hit = false;
				continue;
			}
			spaceData = ItemLocationToInvLocation[spaceData];

			body[curLocation].criticalSpaces[curSpace].inventoryID = spaceData;
			body[curLocation].criticalSpaces[curSpace].hit = false;				//Everything always repaired now.
			
			if (spaceData < 255)
			{
				if (spaceData >= numOther+numWeapons+numAmmos)            
					continue;
					
				inventory[spaceData].bodyLocation = curLocation;

				// The following line assumes the "new" crit hit system...
				body[curLocation].totalSpaces += MasterComponent::masterList[inventory[spaceData].masterID].getSize();
				
				switch (MasterComponent::masterList[inventory[spaceData].masterID].getForm())
				{
					case COMPONENT_FORM_COCKPIT:
						cockpit = spaceData;
						break;

					case COMPONENT_FORM_JUMPJET:
						jumpJets = spaceData;
						break;

					case COMPONENT_FORM_SENSOR:
						sensor = spaceData;
						sensorSystem = SensorManager->newSensor(); // nullptr when the sensor pool is exhausted
						if (sensorSystem)
						{
							sensorSystem->setOwner(this);
							sensorSystem->setRange(MasterComponent::masterList[inventory[sensor].masterID].getSensorRange());
						}
						break;

					case COMPONENT_FORM_HEATSINK:
						inventory[spaceData].bodyLocation = curLocation;
						break;

					case COMPONENT_FORM_AMMO:
						inventory[spaceData].bodyLocation = curLocation;
						break;

					case COMPONENT_FORM_WEAPON:
					case COMPONENT_FORM_WEAPON_ENERGY:
						inventory[spaceData].bodyLocation = curLocation;
						break;

					case COMPONENT_FORM_WEAPON_BALLISTIC:
						inventory[spaceData].bodyLocation = curLocation;
						if ((inventory[spaceData].masterID == MasterComponent::clanAntiMissileSystemID) ||
							(inventory[spaceData].masterID == MasterComponent::innerSphereAntiMissileSystemID))
						{
							if (numAntiMissileSystems >= MAX_ANTI_MISSILE_SYSTEMS)
								Fatal(0, "Too many Anti-Missile Systems");
							else	// a 17th anti-missile space wrote past antiMissileSystem[16] (Fatal does nothing in release)
								antiMissileSystem[numAntiMissileSystems++] = spaceData;
						}
						break;

					case COMPONENT_FORM_WEAPON_MISSILE:
						inventory[spaceData].bodyLocation = curLocation;
						break;

					case COMPONENT_FORM_ACTUATOR:
						if (inventory[spaceData].masterID == MasterComponent::armActuatorID)
						{
							if (curLocation == MECH_BODY_LOCATION_LARM)
								actuator[ACTUATOR_LSHOULDER] = spaceData;
							else if (curLocation == MECH_BODY_LOCATION_RARM)
								actuator[ACTUATOR_RSHOULDER] = spaceData;
						}
						else if (inventory[spaceData].masterID == MasterComponent::legActuatorID)
						{
							if (curLocation == MECH_BODY_LOCATION_LLEG)
								actuator[ACTUATOR_LHIP] = spaceData;
							else if (curLocation == MECH_BODY_LOCATION_RLEG)
								actuator[ACTUATOR_RHIP] = spaceData;
						}
						break;

					case COMPONENT_FORM_ENGINE:
						engine = spaceData;
						break;

					case COMPONENT_FORM_LIFESUPPORT:
						lifeSupport = spaceData;
						break;

					case COMPONENT_FORM_GYROSCOPE:
						gyro = spaceData;
						break;

					case COMPONENT_FORM_ECM:
						ecm = spaceData;
						break;
						
					case COMPONENT_FORM_JAMMER:
						break;
						
					case COMPONENT_FORM_PROBE:
						probe = spaceData;
						break;
				}
			}
		}
	}

	// A chassis CSV whose ComponentPlacement grid omits the sensor item (BT2018 packs built
	// before the grid was emitted) would leave the mech with no sensor system: it never
	// spots enemies, so attackers stay undrawn while firing (mc2_18). Use its sensor item.
	for (long item = 0; !sensorSystem && item < numOther; item++)
	{
		if (MasterComponent::masterList[inventory[item].masterID].getForm() != COMPONENT_FORM_SENSOR)
			continue;
		sensor = item;
		sensorSystem = SensorManager->newSensor();
		if (!sensorSystem)
			break; // pool exhausted
		sensorSystem->setOwner(this);
		sensorSystem->setRange(MasterComponent::masterList[inventory[sensor].masterID].getSensorRange());
	}

	calcAmmoTotals();

	for (long item = numOther; item < (numOther + numWeapons); item++)
	{
		for (long ammoIndex = 0; ammoIndex < numAmmoTypes; ammoIndex++) 
		{
			if (static_cast<long>(MasterComponent::masterList[inventory[item].masterID].getWeaponAmmoMasterId()) == ammoTypeTotal[ammoIndex].masterId)
			{
				inventory[item].ammoIndex = ammoIndex;
				break;
			}
		}
	}

	for (int item = numOther+numWeapons;item<(numOther+numWeapons+numAmmos);item++) 
	{
		for (long ammoIndex = 0; ammoIndex < numAmmoTypes; ammoIndex++) 
		{
			if (inventory[item].masterID == ammoTypeTotal[ammoIndex].masterId) 
			{
				inventory[item].ammoIndex = ammoIndex;
				break;
			}
		}
	}

	for (int item = 0; item < numOther; item++) 
	{
		if ((inventory[item].masterID == MasterComponent::clanAntiMissileSystemID) || (inventory[item].masterID == MasterComponent::innerSphereAntiMissileSystemID)) 
		{
			for (long ammoIndex = 0; ammoIndex < numAmmoTypes; ammoIndex++) {
				if (static_cast<long>(MasterComponent::masterList[inventory[item].masterID].getWeaponAmmoMasterId()) == ammoTypeTotal[ammoIndex].masterId)
				{
					inventory[item].ammoIndex = ammoIndex;
					break;
				}
			}
		}
	}

	if (numArmorComponents)
	{
		float totalArmorPoints = ARMOR_POINTS_PER_NEWARMOR * numArmorComponents;
		
		float armorPercent = ARMOR_HEAD_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_HEAD].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_HEAD].curArmor = armor[MECH_ARMOR_LOCATION_HEAD].maxArmor;
	
		armorPercent = ARMOR_CTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_CTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_CTORSO].curArmor = armor[MECH_ARMOR_LOCATION_CTORSO].maxArmor;
	
		armorPercent = ARMOR_LTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_LTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_LTORSO].curArmor = armor[MECH_ARMOR_LOCATION_LTORSO].maxArmor;
	
		armorPercent = ARMOR_RTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RTORSO].maxArmor;
		
		armorPercent = ARMOR_LARM_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_LARM].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_LARM].curArmor = armor[MECH_ARMOR_LOCATION_LARM].maxArmor;
	
		armorPercent = ARMOR_RARM_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RARM].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RARM].curArmor = armor[MECH_ARMOR_LOCATION_RARM].maxArmor;
	
		armorPercent = ARMOR_LLEG_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_LLEG].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_LLEG].curArmor = armor[MECH_ARMOR_LOCATION_LLEG].maxArmor;
	
		armorPercent = ARMOR_RLEG_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RLEG].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RLEG].curArmor = armor[MECH_ARMOR_LOCATION_RLEG].maxArmor;
	
		armorPercent = ARMOR_RCTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RCTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor;
	
		armorPercent = ARMOR_RLTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RLTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor;
	
		armorPercent = ARMOR_RRTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RRTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor;
	}
	
	calcLegStatus();
	calcTorsoStatus();
	calcFireRanges();

	maxCV = calcCV(true);
	curCV = calcCV(false);
	setThreatRating(-1);

	maxWeaponDamage = calcMaxTargetDamage();

	ObjectTypePtr type = ObjectManager->getObjectType(typeHandle);
	if (type->getExplosionObject() > 0)
		ObjectManager->objTypeManager->load(type->getExplosionObject(), true);
		
	chassisClass = std::to_underlying(getMechClass());

	// logistics data needs to be initialized if you're going to get values
	{ MC2_LOAD_SCOPE("spawn.mech.initVariant.logisticsInit"); LogisticsData::instance->init(); }

	cBills = 10;
	LogisticsVariant* mechVariant = LogisticsData::instance->getVariant(variantName).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
	if (mechVariant)
		cBills = mechVariant->getCost();

	mechFile.close();

	// UNITPROFILE-TYPELOAD-SOURCE-1: numJumpJets is final here (loadout scan
	// complete). This is the real gameplay mech-load path (init(variantNum)).
	refreshDerivedCapabilities();
	recomputeHeatCapacity();

	// LOADOUT-HARDPOINT-JOIN-1 (Phase-2 slice 3): report-only, gated
	// (MC2_UNIT_PROFILE_DATA). Inventory + body locations are final here. Gathers
	// any DECLARED loadout->hardpoint joins and logs coherence findings; stock
	// loadouts declare no hardpoint -> nothing gathered -> silent (gate-ON parity).
	// No runtime/visual-mount change: inventory[].facing / getWeaponNode still own
	// the actual mount (slice 4 routes it through the HardpointId).
	validateLoadoutHardpointJoins(variantName);

	return(NO_ERR);
}

// Stock critical-space table (mech_location_table.h); ids must match the engine enum.
static_assert(mc2::loadout::kTableSize == MAX_MOVER_INVENTORY_ITEMS);
static_assert(mc2::loadout::HEAD == MECH_BODY_LOCATION_HEAD && mc2::loadout::CTORSO == MECH_BODY_LOCATION_CTORSO &&
	mc2::loadout::LTORSO == MECH_BODY_LOCATION_LTORSO && mc2::loadout::RTORSO == MECH_BODY_LOCATION_RTORSO &&
	mc2::loadout::LARM == MECH_BODY_LOCATION_LARM && mc2::loadout::RARM == MECH_BODY_LOCATION_RARM &&
	mc2::loadout::LLEG == MECH_BODY_LOCATION_LLEG && mc2::loadout::RLEG == MECH_BODY_LOCATION_RLEG);
static const auto& logisticsTable = mc2::loadout::kLogisticsTable;

constexpr int JUMPJET_SLOT = 16;
constexpr int SENSOR_SLOT = 12;
constexpr int ELECTRONIC_SLOT = 13;
constexpr int WEAPONAMMO_SLOT = 17;
bool BattleMech::resetComponents (long totalComponents, long *componentList, bool replaceElectronics)
{
	// Create a master component list for this mech.
	// Remove all of the components logistics can replace.
	// Add back in all of the components logistics replaced.
	// Put in the right body locations using the above table.
	int32_t localMasterComponentList[MAX_MOVER_INVENTORY_ITEMS]{};
	mc2::components::resetSnapshot(localMasterComponentList, inventory,
		numOther + numWeapons + numAmmos, ItemLocationToInvLocation, logisticsTable);
	if (replaceElectronics) {
		for (auto& id : localMasterComponentList) {
			if (id == 0xff) continue;
			const auto form = MasterComponent::masterList[id].getForm();
			if (form == COMPONENT_FORM_SENSOR || form == COMPONENT_FORM_ECM || form == COMPONENT_FORM_PROBE)
				id = 0xff;
		}
	}

	float newArmorPoints = 0.0f;
	// Rebuilding a loadout always starts with the standard engine.
	localMasterComponentList[0] = 1;
	long numElectronics = 0;
	long pendingWeaponCursor = 0;

	// MECH-LOCATION-MOUNTS-1: weapons and ammo are mounted in the body location the mech lab placed
	// them in (pendingComponentLocations, component-list order); without one they keep the legacy
	// sequential mount. weaponSlots/ammoSlots remember the table slot of each item in list order so
	// the inventory order (and with it every weapon-node/mount lookup) is unchanged.
	bool slotUsed[MAX_MOVER_INVENTORY_ITEMS] = {};
	long weaponSlots[MAX_MOVER_INVENTORY_ITEMS];
	long ammoSlots[MAX_MOVER_INVENTORY_ITEMS];
	long numWeaponSlots = 0;
	long numAmmoSlots = 0;
	const bool mountedByLocation = mc2::components::mountedByLocation(std::span<const int>(pendingComponentLocations,
		static_cast<size_t>(std::min<long>(numPendingComponentLocations, totalComponents))));
	for (long t = 0; (mountedByLocation || weaponsMountedByLocation) && t < MAX_MOVER_INVENTORY_ITEMS; t++)
	{
		const long stale = localMasterComponentList[t];
		if (stale && stale != 255)
		{
			const long form = MasterComponent::masterList[stale].getForm();
			if (form == COMPONENT_FORM_WEAPON || form == COMPONENT_FORM_WEAPON_ENERGY ||
				form == COMPONENT_FORM_WEAPON_BALLISTIC || form == COMPONENT_FORM_WEAPON_MISSILE ||
				form == COMPONENT_FORM_AMMO)
				localMasterComponentList[t] = 0xff;
		}
	}

	for (long newItems = 0;newItems < totalComponents;newItems++)
	{
		const long componentId = componentList[newItems];
		if (componentId < 0 || componentId >= MasterComponent::numComponents || componentId == 255)
			continue;
		switch (MasterComponent::masterList[componentId].getForm())
		{
			case COMPONENT_FORM_HEATSINK:
				continue;
				break;

			case COMPONENT_FORM_ENGINE:
				localMasterComponentList[0] = componentList[newItems];
				continue;

			case COMPONENT_FORM_COCKPIT:
			case COMPONENT_FORM_LIFESUPPORT:
			case COMPONENT_FORM_GYROSCOPE:
			case COMPONENT_FORM_POWER_AMPLIFIER:
			case COMPONENT_FORM_CASE:
			case COMPONENT_FORM_ACTUATOR:
				mc2::content::error(mc2::content::Kind::WeaponAmmo, name, "invalid component in loadout; skipped");
				break;
				
			case COMPONENT_FORM_SENSOR:
				localMasterComponentList[SENSOR_SLOT] = componentList[newItems];
			break;
			
			case COMPONENT_FORM_ECM:
			case COMPONENT_FORM_PROBE:
			case COMPONENT_FORM_JAMMER:
				if (numElectronics == 3)
					return false;
				localMasterComponentList[ELECTRONIC_SLOT + numElectronics++] = componentList[newItems];
				break;

			case COMPONENT_FORM_BULK:
				newArmorPoints += MasterComponent::masterList[componentList[newItems]].getWeaponDamage();
			break;			
			
			case COMPONENT_FORM_JUMPJET:
				localMasterComponentList[JUMPJET_SLOT] = componentList[newItems];
			break;			
		}
	}
	
	if (mountedByLocation)
		for (long t = 0; t < MAX_MOVER_INVENTORY_ITEMS; ++t)
			slotUsed[t] = localMasterComponentList[t] && localMasterComponentList[t] != 255;

	auto mountWeaponAmmo = [&](long masterId, long location)
	{
		auto picked = mc2::components::pickWeaponAmmoSlot(logisticsTable, WEAPONAMMO_SLOT, slotUsed, location);
		if (!picked && location >= 0)
			picked = mc2::components::pickWeaponAmmoSlot(logisticsTable, 0, slotUsed, location);
		// Spillover: the placed location is full (a saved loadout the lab accepted), so mount in any free weapon/ammo slot
		// instead of removing the mech from the mission (MECH-NO-DROP).
		if (!picked && location >= 0)
		{
			picked = mc2::components::pickWeaponAmmoSlot(logisticsTable, WEAPONAMMO_SLOT, slotUsed, -1);
			if (picked)
				mc2::content::error(mc2::content::Kind::WeaponAmmo, name, "location full; weapon/ammo mounted in another location");
		}
		if (!picked || numWeaponSlots + numAmmoSlots >= 54)
			return false;
		const long slot = static_cast<long>(*picked);
		slotUsed[slot] = true;
		localMasterComponentList[slot] = masterId;
		if (MasterComponent::masterList[masterId].getForm() == COMPONENT_FORM_AMMO)
			ammoSlots[numAmmoSlots++] = slot;
		else
			weaponSlots[numWeaponSlots++] = slot;
		return true;
	};

	for (long i = 0; i < totalComponents; ++i)
	{
		const long componentId = componentList[i];
		if (componentId < 0 || componentId >= MasterComponent::numComponents || componentId == 255)
			continue;
		auto& item = MasterComponent::masterList[componentId];
		const auto form = item.getForm();
		if (form != COMPONENT_FORM_WEAPON && form != COMPONENT_FORM_WEAPON_ENERGY &&
			form != COMPONENT_FORM_WEAPON_BALLISTIC && form != COMPONENT_FORM_WEAPON_MISSILE &&
			form != COMPONENT_FORM_AMMO)
			continue;
		const long location = i < numPendingComponentLocations ? pendingComponentLocations[i] : -1;
		const auto ammo = item.getWeaponAmmoMasterId();
		if (!mountWeaponAmmo(componentId, location) || (ammo && !mountWeaponAmmo(ammo, location)))
			return false;
	}

	if (!mountedByLocation)
	{
		// Legacy: every weapon/ammo entry in table order, exactly as the sequential loops did.
		numWeaponSlots = numAmmoSlots = 0;
		for (long t = 0; t < MAX_MOVER_INVENTORY_ITEMS; t++)
		{
			const long id = localMasterComponentList[t];
			if (!id || id == 255)
				continue;
			const auto form = MasterComponent::masterList[id].getForm();
			if (form == COMPONENT_FORM_AMMO)
				ammoSlots[numAmmoSlots++] = t;
			else if (form == COMPONENT_FORM_WEAPON || form == COMPONENT_FORM_WEAPON_ENERGY ||
				form == COMPONENT_FORM_WEAPON_BALLISTIC || form == COMPONENT_FORM_WEAPON_MISSILE)
				weaponSlots[numWeaponSlots++] = t;
		}
	}

	appearance->resetWeaponNodes();

	armorBaseline.restore(armor, numArmorComponents);
	//If we added Armor to the mech, remove the armor so that player's new armor
	// components are all that is added, adjust the max and current armor settings.
	if (numArmorComponents)
	{
		float totalArmorPoints = ARMOR_POINTS_PER_NEWARMOR * numArmorComponents;

		long armorPercent = ARMOR_HEAD_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_HEAD].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_HEAD].curArmor = armor[MECH_ARMOR_LOCATION_HEAD].maxArmor;

		armorPercent = ARMOR_CTORSO_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_CTORSO].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_CTORSO].curArmor = armor[MECH_ARMOR_LOCATION_CTORSO].maxArmor;

		armorPercent = ARMOR_LTORSO_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_LTORSO].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_LTORSO].curArmor = armor[MECH_ARMOR_LOCATION_LTORSO].maxArmor;

		armorPercent = ARMOR_RTORSO_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_RTORSO].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_RTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RTORSO].maxArmor;

		armorPercent = ARMOR_LARM_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_LARM].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_LARM].curArmor = armor[MECH_ARMOR_LOCATION_LARM].maxArmor;

		armorPercent = ARMOR_RARM_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_RARM].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_RARM].curArmor = armor[MECH_ARMOR_LOCATION_RARM].maxArmor;

		armorPercent = ARMOR_LLEG_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_LLEG].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_LLEG].curArmor = armor[MECH_ARMOR_LOCATION_LLEG].maxArmor;

		armorPercent = ARMOR_RLEG_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_RLEG].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_RLEG].curArmor = armor[MECH_ARMOR_LOCATION_RLEG].maxArmor;

		armorPercent = ARMOR_RCTORSO_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_RCTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor;

		armorPercent = ARMOR_RLTORSO_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_RLTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor;

		armorPercent = ARMOR_RRTORSO_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor -= armorPercent;
		armor[MECH_ARMOR_LOCATION_RRTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor;
	}

	weaponsMountedByLocation = mountedByLocation;
	numJumpJets = 0;
	numAntiMissileSystems = numOther = numWeapons = numAmmos = 0;

	long realItemNum = 0;
	MemSet(ItemLocationToInvLocation, 0xff);

	for (long curItem = 0;curItem < MAX_MOVER_INVENTORY_ITEMS;curItem++)
	{
		inventory[realItemNum].masterID = localMasterComponentList[curItem];
		
		if (inventory[realItemNum].masterID && (inventory[realItemNum].masterID != 255))
		{
			switch (MasterComponent::masterList[inventory[realItemNum].masterID].getForm()) 
			{
				case COMPONENT_FORM_JUMPJET:
					numJumpJets = 5;
				case COMPONENT_FORM_COCKPIT:
				case COMPONENT_FORM_SENSOR:
				case COMPONENT_FORM_LIFESUPPORT:
				case COMPONENT_FORM_GYROSCOPE:
				case COMPONENT_FORM_POWER_AMPLIFIER:
				case COMPONENT_FORM_ECM:
				case COMPONENT_FORM_PROBE:
				case COMPONENT_FORM_JAMMER:
				case COMPONENT_FORM_BULK:
				case COMPONENT_FORM_CASE:
				case COMPONENT_FORM_ACTUATOR:
				case COMPONENT_FORM_ENGINE:
				case COMPONENT_FORM_HEATSINK:
					numOther++;
					inventory[realItemNum].health = MasterComponent::masterList[inventory[realItemNum].masterID].getHealth();
					inventory[realItemNum].disabled = false;
					inventory[realItemNum].amount = 1;
					inventory[realItemNum].ammoIndex = -1;
					inventory[realItemNum].readyTime = 0.0;
					inventory[realItemNum].bodyLocation = 255;
					ItemLocationToInvLocation[curItem] = realItemNum;
					realItemNum++;
					break;
				
				case COMPONENT_FORM_WEAPON:
				case COMPONENT_FORM_WEAPON_ENERGY:
				case COMPONENT_FORM_WEAPON_BALLISTIC:
				case COMPONENT_FORM_WEAPON_MISSILE:
					//Ignore weapons until second pass
					break;
					
				case COMPONENT_FORM_AMMO:
					//Ignore AMMO until third pass
					break;
			}
		}
	}

	for (long weaponOrdinal = 0;weaponOrdinal < numWeaponSlots;weaponOrdinal++)
	{
		const int curItem = static_cast<int>(weaponSlots[weaponOrdinal]);
		inventory[realItemNum].masterID = localMasterComponentList[curItem];
		
		if (inventory[realItemNum].masterID && (inventory[realItemNum].masterID != 255))
		{
			long sourceWeaponType;
			if (MasterComponent::masterList[inventory[realItemNum].masterID].getForm() == COMPONENT_FORM_WEAPON_MISSILE)
				sourceWeaponType = MECH3D_WEAPONTYPE_MISSILE;
			else if (MasterComponent::masterList[inventory[realItemNum].masterID].getForm() == COMPONENT_FORM_WEAPON_BALLISTIC)
				sourceWeaponType = MECH3D_WEAPONTYPE_BALLISTIC;
			else if (MasterComponent::masterList[inventory[realItemNum].masterID].getForm() == COMPONENT_FORM_WEAPON_ENERGY) 
				sourceWeaponType = MECH3D_WEAPONTYPE_ENERGY;
			else
				sourceWeaponType = MECH3D_WEAPONTYPE_ANY;
			switch (MasterComponent::masterList[inventory[realItemNum].masterID].getForm()) 
			{
				case COMPONENT_FORM_JUMPJET:
				case COMPONENT_FORM_COCKPIT:
				case COMPONENT_FORM_SENSOR:
				case COMPONENT_FORM_LIFESUPPORT:
				case COMPONENT_FORM_GYROSCOPE:
				case COMPONENT_FORM_POWER_AMPLIFIER:
				case COMPONENT_FORM_ECM:
				case COMPONENT_FORM_PROBE:
				case COMPONENT_FORM_JAMMER:
				case COMPONENT_FORM_BULK:
				case COMPONENT_FORM_CASE:
				case COMPONENT_FORM_ACTUATOR:
				case COMPONENT_FORM_ENGINE:
				case COMPONENT_FORM_HEATSINK:
					break;
				
				case COMPONENT_FORM_WEAPON:
				case COMPONENT_FORM_WEAPON_ENERGY:
				case COMPONENT_FORM_WEAPON_BALLISTIC:
				case COMPONENT_FORM_WEAPON_MISSILE:
					numWeapons++;
								
					inventory[realItemNum].health = MasterComponent::masterList[inventory[realItemNum].masterID].getHealth();
					inventory[realItemNum].disabled = false;
					inventory[realItemNum].amount = 1;
					inventory[realItemNum].ammoIndex = -1;
					// GETWEAPONNODE-HARDPOINT-ADAPTER-1 (Phase-2 slice 4): route the
					// weapon-node mount through the item's declared HardpointId when one
					// resolves to a real model socket; else the legacy least-used
					// round-robin. Stock items carry hardpointId==0 -> always fallback ->
					// byte-identical mount (parity). Returns the same node-index domain.
					// BT2018-FIRST-CLASS P7: the mech-lab mount of this weapon (component-list order).
					inventory[realItemNum].hardpointId = (pendingWeaponCursor < numPendingPackageMounts)
						? pendingPackageMounts[pendingWeaponCursor] : 0u;
					++pendingWeaponCursor;
					inventory[realItemNum].facing = static_cast<unsigned char>(resolveWeaponMountNode(inventory[realItemNum], sourceWeaponType));
					inventory[realItemNum].readyTime = 0.0;
					inventory[realItemNum].bodyLocation = 255;
					inventory[realItemNum].effectiveness = static_cast<short>((MasterComponent::masterList[inventory[realItemNum].masterID].getWeaponDamage() * 10.0 /	// damage over 10 seconds
													 MasterComponent::masterList[inventory[realItemNum].masterID].getWeaponRecycleTime()));
					inventory[realItemNum].effectiveness *= weaponMaxRange(inventory[realItemNum].masterID) / 24;
					ItemLocationToInvLocation[curItem] = realItemNum;
					realItemNum++;
					
					break;
					
				case COMPONENT_FORM_AMMO:
					break;
			}
		}
	}

	for (long ammoOrdinal = 0;ammoOrdinal < numAmmoSlots;ammoOrdinal++)
	{
		const int curItem = static_cast<int>(ammoSlots[ammoOrdinal]);
		inventory[realItemNum].masterID = localMasterComponentList[curItem];
		
		if (inventory[realItemNum].masterID && (inventory[realItemNum].masterID != 255))
		{
			switch (MasterComponent::masterList[inventory[realItemNum].masterID].getForm()) 
			{
				case COMPONENT_FORM_JUMPJET:
				case COMPONENT_FORM_COCKPIT:
				case COMPONENT_FORM_SENSOR:
				case COMPONENT_FORM_LIFESUPPORT:
				case COMPONENT_FORM_GYROSCOPE:
				case COMPONENT_FORM_POWER_AMPLIFIER:
				case COMPONENT_FORM_ECM:
				case COMPONENT_FORM_PROBE:
				case COMPONENT_FORM_JAMMER:
				case COMPONENT_FORM_BULK:
				case COMPONENT_FORM_CASE:
				case COMPONENT_FORM_ACTUATOR:
				case COMPONENT_FORM_ENGINE:
				case COMPONENT_FORM_HEATSINK:
					break;
				
				case COMPONENT_FORM_WEAPON:
				case COMPONENT_FORM_WEAPON_ENERGY:
				case COMPONENT_FORM_WEAPON_BALLISTIC:
				case COMPONENT_FORM_WEAPON_MISSILE:
					break;
					
				case COMPONENT_FORM_AMMO:
					numAmmos++;
					inventory[realItemNum].health = MasterComponent::masterList[inventory[realItemNum].masterID].getHealth();
					inventory[realItemNum].disabled = false;
					inventory[realItemNum].amount = 1;
					inventory[realItemNum].ammoIndex = -1;
					inventory[realItemNum].readyTime = 0.0;
					inventory[realItemNum].bodyLocation = 255;
		
					// Since the ammo amount in the profile is amount per ton, let's make the
					// amount equal to the number of missiles/bullets/whatever. If it's set
					// to 255, use the default amount per ton as defined in the component
					// table...
					// Ammo per ton is always fully stocked.  I.e. always -1 or 255
					inventory[realItemNum].amount = MasterComponent::masterList[inventory[realItemNum].masterID].getAmmoPerTon();
					inventory[realItemNum].ammoIndex = -1;
					inventory[realItemNum].startAmount = inventory[realItemNum].amount;
					inventory[realItemNum].health = MasterComponent::masterList[inventory[realItemNum].masterID].getHealth();
					inventory[realItemNum].disabled = false;
					inventory[realItemNum].readyTime = 0.0;
					inventory[realItemNum].bodyLocation = 255;

					ItemLocationToInvLocation[curItem] = realItemNum;
					realItemNum++;
					break;
			}
		}
	}

	if (newArmorPoints > 0.0f)
	{
		float totalArmorPoints = newArmorPoints;
		
		float armorPercent = ARMOR_HEAD_PERCENT * totalArmorPoints;
		armor[MECH_ARMOR_LOCATION_HEAD].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_HEAD].curArmor = armor[MECH_ARMOR_LOCATION_HEAD].maxArmor;
	
		armorPercent = ARMOR_CTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_CTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_CTORSO].curArmor = armor[MECH_ARMOR_LOCATION_CTORSO].maxArmor;
	
		armorPercent = ARMOR_LTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_LTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_LTORSO].curArmor = armor[MECH_ARMOR_LOCATION_LTORSO].maxArmor;
	
		armorPercent = ARMOR_RTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RTORSO].maxArmor;
		
		armorPercent = ARMOR_LARM_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_LARM].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_LARM].curArmor = armor[MECH_ARMOR_LOCATION_LARM].maxArmor;
	
		armorPercent = ARMOR_RARM_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RARM].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RARM].curArmor = armor[MECH_ARMOR_LOCATION_RARM].maxArmor;
	
		armorPercent = ARMOR_LLEG_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_LLEG].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_LLEG].curArmor = armor[MECH_ARMOR_LOCATION_LLEG].maxArmor;
	
		armorPercent = ARMOR_RLEG_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RLEG].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RLEG].curArmor = armor[MECH_ARMOR_LOCATION_RLEG].maxArmor;
	
		armorPercent = ARMOR_RCTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RCTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor;
	
		armorPercent = ARMOR_RLTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RLTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor;
	
		armorPercent = ARMOR_RRTORSO_PERCENT * totalArmorPoints; 
		armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor += armorPercent;
		armor[MECH_ARMOR_LOCATION_RRTORSO].curArmor = armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor;
	}
	
	if (hasPendingArmorAllocation) armorBaseline.apply(armor, pendingArmorAllocation);
	hasPendingArmorAllocation = false;
	// Save records retain the legacy count of 32-point armor units.
	numArmorComponents = static_cast<int32_t>(newArmorPoints / ARMOR_POINTS_PER_NEWARMOR);

	// Reset the quick Access components in case they removed them in logistics.
	// SHould only need to do jump jets!!
	jumpJets = 255;
	if (replaceElectronics) {
		sensor = ecm = probe = 255;
		if (sensorSystem) sensorSystem->setRange(0);
	}

	for (long curLocation = 0; curLocation < NUM_MECH_BODY_LOCATIONS; curLocation++) 
	{
		body[curLocation].CASE = true;	//ALL MC2 Mechs have CASE everywhere.

		
		
		long numSpaces = NumLocationCriticalSpaces[curLocation];
		body[curLocation].totalSpaces = 0;

		for (long curSpace = 0; curSpace < numSpaces; curSpace++)
		{
			unsigned char spaceData = 0xff;
			for (long curTable = 0;curTable < MAX_MOVER_INVENTORY_ITEMS;curTable++)
			{
				if ((logisticsTable[curTable].bodyLocation == curLocation) &&
					(logisticsTable[curTable].slotNumber == curSpace))
				{
					spaceData = curTable;
					break;
				}
			}

			gosASSERT(spaceData < MAX_MOVER_INVENTORY_ITEMS || spaceData == 0xff);
			if (spaceData >= MAX_MOVER_INVENTORY_ITEMS)
			{
				body[curLocation].criticalSpaces[curSpace].inventoryID = 0xff;
				body[curLocation].criticalSpaces[curSpace].hit = false;				//Everything always repaired now.
				continue;
			}
			
			spaceData = ItemLocationToInvLocation[spaceData];
			
			body[curLocation].criticalSpaces[curSpace].inventoryID = spaceData;
			body[curLocation].criticalSpaces[curSpace].hit = false;				//Everything always repaired now.
			
			if (spaceData < 255)
			{
				if (spaceData >= numOther+numWeapons+numAmmos)
					continue;
					
				inventory[spaceData].bodyLocation = curLocation;

				// The following line assumes the "new" crit hit system...
				body[curLocation].totalSpaces += MasterComponent::masterList[inventory[spaceData].masterID].getSize();
				
				switch (MasterComponent::masterList[inventory[spaceData].masterID].getForm())
				{
					case COMPONENT_FORM_COCKPIT:
						cockpit = spaceData;
						break;

					case COMPONENT_FORM_JUMPJET:
						jumpJets = spaceData;
						break;

					case COMPONENT_FORM_SENSOR:
						sensor = spaceData;
						if (replaceElectronics) {
							if (!sensorSystem) {
								sensorSystem = SensorManager->newSensor();
								if (sensorSystem)
									sensorSystem->setOwner(this);
							}
							if (sensorSystem)
								sensorSystem->setRange(MasterComponent::masterList[inventory[sensor].masterID].getSensorRange());
						}
						break;

					case COMPONENT_FORM_HEATSINK:
						inventory[spaceData].bodyLocation = curLocation;
						break;

					case COMPONENT_FORM_AMMO:
						inventory[spaceData].bodyLocation = curLocation;
						break;

					case COMPONENT_FORM_WEAPON:
					case COMPONENT_FORM_WEAPON_ENERGY:
						inventory[spaceData].bodyLocation = curLocation;
						break;

					case COMPONENT_FORM_WEAPON_BALLISTIC:
						inventory[spaceData].bodyLocation = curLocation;
						if ((inventory[spaceData].masterID == MasterComponent::clanAntiMissileSystemID) ||
							(inventory[spaceData].masterID == MasterComponent::innerSphereAntiMissileSystemID))
						{
							if (numAntiMissileSystems >= MAX_ANTI_MISSILE_SYSTEMS)
								Fatal(0, "Too many Anti-Missile Systems");
							else	// a 17th anti-missile space wrote past antiMissileSystem[16] (Fatal does nothing in release)
								antiMissileSystem[numAntiMissileSystems++] = spaceData;
						}
						break;

					case COMPONENT_FORM_WEAPON_MISSILE:
						inventory[spaceData].bodyLocation = curLocation;
						break;

					case COMPONENT_FORM_ACTUATOR:
						if (inventory[spaceData].masterID == MasterComponent::armActuatorID)
						{
							if (curLocation == MECH_BODY_LOCATION_LARM)
								actuator[ACTUATOR_LSHOULDER] = spaceData;
							else if (curLocation == MECH_BODY_LOCATION_RARM)
								actuator[ACTUATOR_RSHOULDER] = spaceData;
						}
						else if (inventory[spaceData].masterID == MasterComponent::legActuatorID)
						{
							if (curLocation == MECH_BODY_LOCATION_LLEG)
								actuator[ACTUATOR_LHIP] = spaceData;
							else if (curLocation == MECH_BODY_LOCATION_RLEG)
								actuator[ACTUATOR_RHIP] = spaceData;
						}
						break;

					case COMPONENT_FORM_ENGINE:
						engine = spaceData;
						break;

					case COMPONENT_FORM_LIFESUPPORT:
						lifeSupport = spaceData;
						break;

					case COMPONENT_FORM_GYROSCOPE:
						gyro = spaceData;
						break;

					case COMPONENT_FORM_ECM:
						ecm = spaceData;
						break;
						
					case COMPONENT_FORM_JAMMER:
						break;
						
					case COMPONENT_FORM_PROBE:
						probe = spaceData;
						break;
				}
			}
		}
	}

	calcAmmoTotals();

	for (int item = numOther; item < (numOther + numWeapons); item++) 
	{
		for (long ammoIndex = 0; ammoIndex < numAmmoTypes; ammoIndex++) 
		{
			if (static_cast<long>(MasterComponent::masterList[inventory[item].masterID].getWeaponAmmoMasterId()) == ammoTypeTotal[ammoIndex].masterId)
			{
				inventory[item].ammoIndex = ammoIndex;
				break;
			}
		}
	}

	for (int item = numOther+numWeapons;item<(numOther+numWeapons+numAmmos);item++) 
	{
		for (long ammoIndex = 0; ammoIndex < numAmmoTypes; ammoIndex++) 
		{
			if (inventory[item].masterID == ammoTypeTotal[ammoIndex].masterId) 
			{
				inventory[item].ammoIndex = ammoIndex;
				break;
			}
		}
	}

	for (int item = 0; item < numOther; item++) 
	{
		if ((inventory[item].masterID == MasterComponent::clanAntiMissileSystemID) || (inventory[item].masterID == MasterComponent::innerSphereAntiMissileSystemID)) 
		{
			for (long ammoIndex = 0; ammoIndex < numAmmoTypes; ammoIndex++) {
				if (static_cast<long>(MasterComponent::masterList[inventory[item].masterID].getWeaponAmmoMasterId()) == ammoTypeTotal[ammoIndex].masterId)
				{
					inventory[item].ammoIndex = ammoIndex;
					break;
				}
			}
		}
	}

	calcFireRanges();

	maxCV = calcCV(true);
	curCV = calcCV(false);
	setThreatRating(-1);

	maxWeaponDamage = calcMaxTargetDamage();

	setHeatLoadout({componentList, static_cast<size_t>(totalComponents)});
	return true;
}
