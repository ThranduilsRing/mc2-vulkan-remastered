// The game side of campaign_extra.h: what a mission leaves on a 'Mech and its pilot, what the next one starts with, and the save block.
#include "campaign_extra_game.h"
#include "career_archive.h"
#include "inifile.h"
#include "logisticsdata_internal.h"
#include "mc2str.h"
#include "mech.h"
#include "mech_internal.h"
#include "objmgr.h"
#include "utils/mc2log.h"
#include "warrior.h"
#include <cmath>

namespace mc2::extra {
namespace {
constexpr const char* kBlock = "CampaignExtra";
int lost( float full, float left ) { return static_cast<int>( std::lround( std::clamp( full - left, 0.f, 9999.f ) ) ); }
bool needed( int location )   // without it the 'Mech lies on the field
{
	return location != MECH_BODY_LOCATION_LARM && location != MECH_BODY_LOCATION_RARM && location != MECH_BODY_LOCATION_LTORSO && location != MECH_BODY_LOCATION_RTORSO;
}
}

Damage damageOf( BattleMech& m )
{
	static_assert( std::tuple_size_v<decltype( Damage::armor )> == NUM_MECH_ARMOR_LOCATIONS && std::tuple_size_v<decltype( Damage::structure )> == NUM_MECH_BODY_LOCATIONS );
	Damage d;
	for ( int i = 0; i < NUM_MECH_ARMOR_LOCATIONS; ++i )
	{
		d.armor[i] = lost( m.armor[i].maxArmor, m.armor[i].curArmor );
		d.armorFull += static_cast<int>( m.armor[i].maxArmor );
	}
	for ( int i = 0; i < NUM_MECH_BODY_LOCATIONS; ++i )
	{
		d.structure[i] = lost( m.body[i].maxInternalStructure, m.body[i].curInternalStructure );
		d.structureFull += static_cast<int>( m.body[i].maxInternalStructure );
		if ( needed( i ) && m.body[i].curInternalStructure <= 0 ) d.wreck = 1;
	}
	if ( m.engine < m.numOther )
	{
		d.engine = static_cast<int>( std::clamp( m.getInventoryDamage( m.engine ), 0L, 99L ) );
		if ( m.inventory[m.engine].disabled ) d.wreck = 1;
	}
	return d;
}

void apply( const Damage& d, long mover )
{
	if ( !d.any() ) return;
	auto* object = ObjectManager->get( mover );
	if ( !object || object->getObjectClass() != BATTLEMECH ) return;
	auto& m = *static_cast<BattleMech*>( object );
	for ( int i = 0; i < NUM_MECH_ARMOR_LOCATIONS; ++i ) m.armor[i].curArmor = std::max( 0.f, m.armor[i].maxArmor - static_cast<float>( d.armor[i] ) );
	if ( m.engine < m.numOther )
		for ( int i = 0; i < d.engine && m.inventory[m.engine].health > 1; ++i ) --m.inventory[m.engine].health;
	for ( int i = 0; i < NUM_MECH_BODY_LOCATIONS; ++i )
	{
		auto& part = m.body[i];
		if ( !d.structure[i] || part.maxInternalStructure <= 0 ) continue;
		part.curInternalStructure = std::max( needed( i ) ? 1.f : 0.f, part.maxInternalStructure - static_cast<float>( d.structure[i] ) );
		part.damageState = part.curInternalStructure <= 0 ? IS_DAMAGE_DESTROYED : part.curInternalStructure / part.maxInternalStructure <= 0.5f ? IS_DAMAGE_PARTIAL : IS_DAMAGE_NONE;
		if ( part.curInternalStructure > 0 ) continue;
		// A lost arm or side takes what is mounted in it, quietly: this is no hit of this mission.
		m.armor[i].curArmor = 0;
		for ( int s = 0; s < NumLocationCriticalSpaces[i]; ++s )
		{
			part.criticalSpaces[s].hit = true;
			if ( const int item = part.criticalSpaces[s].inventoryID; item < m.numOther + m.numWeapons + m.numAmmos && item != m.engine ) m.inventory[item].disabled = true;
		}
		if ( i == MECH_BODY_LOCATION_LARM ) m.getAppearance()->blowLeftArm();
		if ( i == MECH_BODY_LOCATION_RARM ) m.getAppearance()->blowRightArm();
	}
	m.calcTorsoStatus();
	m.calcLegStatus();
	m.calcWeaponEffectiveness( false );
	m.calcFireRanges();
}
}

using namespace mc2::extra;

bool LogisticsData::inStock( const LogisticsVariant* v ) const
{
	if ( !missionInfo->linear().stock ) return true;
	const auto f = extra.stock.find( v->getName() );
	return f != extra.stock.end() && f->second > 0;
}

// Each stage adds the pieces of its missions' purchase files once, whichever of them the player picks and however often. A save without the
// block (stockStages 0) catches up on the stages behind it.
void LogisticsData::addStock()
{
	if ( !missionInfo->linear().stock ) return;
	for ( ; extra.stockStages <= missionInfo->stage(); ++extra.stockStages )
		for ( const std::string& name : missionInfo->purchaseFilesOf( extra.stockStages ) )
		{
			FitIniFile purchase;
			if ( NO_ERR != purchase.open( name.c_str() ) || NO_ERR != purchase.seekBlock( "Stock" ) ) continue;
			for ( int i = 0; i < 255; ++i )
			{
				char unit[256] = "";
				long count = 1;
				if ( NO_ERR != purchase.readIdString( std::format( "Unit{}", i ).c_str(), unit, 255 ) ) break;
				purchase.readIdLong( std::format( "Count{}", i ).c_str(), count );
				extra.stock[unit] += std::clamp( count, 0L, 999L );
			}
		}
}

bool LogisticsData::saveExtra( FitIniFile& file )
{
	if ( !missionInfo->linear().saveExtra ) return true;
	extra.mechs.clear();
	extra.wounds.clear();
	for ( std::size_t i = 0; i < inventory.size(); ++i )
		if ( inventory[i]->damage.any() ) extra.mechs.push_back( { static_cast<long>( i ), inventory[i]->getName(), inventory[i]->damage } );
	for ( const LogisticsPilot& p : pilots )
		if ( p.wounds > 0 && !p.isDead() ) extra.wounds[p.getFileName()] = p.wounds;
	std::string body = mc2::extra::write( extra );
	return file.writeBlock( kBlock ) > 0 && file.write( reinterpret_cast<unsigned char*>( body.data() ), static_cast<unsigned long>( body.size() ) ) == static_cast<long>( body.size() );
}

void LogisticsData::loadExtra( FitIniFile& file, const std::vector<LogisticsMech*>& entries )
{
	extra = {};
	if ( !missionInfo->linear().saveExtra ) return;
	const auto raw = mc2::career::captureRaw( file, kBlock );
	if ( !raw || raw->empty() )
	{
		MC2_LOG(Core, Info, "campaign extra: {}; every unit is whole, every pilot well", raw ? "the save has no block" : "the save's block is too large");
		return;
	}
	extra = mc2::extra::read( *raw );
	int skipped = extra.bad;
	for ( const MechRow& row : extra.mechs )
	{
		LogisticsMech* m = row.entry < static_cast<long>( entries.size() ) ? entries[row.entry] : nullptr;
		if ( m && mc2::str::iequals( m->getName(), row.variant ) ) m->damage = row.damage;
		else ++skipped;
	}
	for ( LogisticsPilot& p : pilots )
		if ( const auto f = extra.wounds.find( p.getFileName() ); f != extra.wounds.end() ) p.wounds = static_cast<int>( f->second );
	if ( skipped || extra.dropped )
		MC2_LOG(Core, Warn, "campaign extra: {} lines could not be used{}", skipped, extra.dropped ? "; the text of a newer build is larger than 64 KB and is not kept" : "");
}

long LogisticsData::dropBonus() const
{
	const long rate = missionInfo->linear().bonusPer5Tons;
	if ( !rate || deployedMechSnapshot.empty() ) return 0;   // a mission resumed from a checkpoint does not know what was dropped
	float tons = 0;
	for ( const DeployedMechSnapshot& s : deployedMechSnapshot )
		if ( s.pVariant ) tons += s.pVariant->getMaxWeight();
	return std::max( 0L, static_cast<long>( ( static_cast<float>( getMaxDropWeight() ) - tons ) / 5 ) ) * rate;
}

long LogisticsData::repairCost( const LogisticsMech& m ) const { return m.damage.cost( missionInfo->linear().repair ); }
