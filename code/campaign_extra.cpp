// The game side of campaign_extra.h: what a mission leaves on a 'Mech and its pilot, what the next one starts with, and the save block.
#include "campaign_extra_game.h"
#include "career_archive.h"
#include "game_rules.h"
#include "inifile.h"
#include "logisticsdata_internal.h"
#include "logisticserrors.h"
#include "logistics_save_version.h"
#include "mc2str.h"
#include "mech.h"
#include "mech_internal.h"
#include "net/match_end.h"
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
	// Separate cursor lets a pre-shop save catch up without replenishing units.
	if ( partsByWeight() || missionInfo->linear().packageLab )
		for ( ; extra.offerStages <= missionInfo->stage(); ++extra.offerStages )
			for ( const auto& name : missionInfo->purchaseFilesOf( extra.offerStages ) )
			{
				FitIniFile list;
				if ( list.open( name.c_str() ) != NO_ERR || list.seekBlock( "LooseParts" ) != NO_ERR ) continue;
				for ( int i = 0; i < 64; ++i )
				{
					long id, component, count, price;
					if ( list.readIdLong( std::format( "Source{}", i ).c_str(), id ) != NO_ERR ) break;
					if ( list.readIdLong( std::format( "Component{}", i ).c_str(), component ) != NO_ERR ||
					     list.readIdLong( std::format( "Count{}", i ).c_str(), count ) != NO_ERR ||
					     list.readIdLong( std::format( "Price{}", i ).c_str(), price ) != NO_ERR || price < 0 ) continue;
					if ( missionInfo->linear().packageLab )
					{
						// Use the same component cost as a whole unit. A cheaper price here
						// would let a player profit by mounting a gun and selling the unit.
						auto c = getComponent( component );
						if ( !c || !c->get().isWeapon() || id != component ) continue;
						price = c->get().getCost();
						// The first delivery can also seed the company's own spares.
						// The saved offer cursor consumes it even if all are later sold.
						long owned = 0;
						if ( extra.offerStages == 0 && list.readIdLong( std::format( "Owned{}", i ).c_str(), owned ) == NO_ERR && owned > 0 )
							extra.parts[std::to_string( component )] += std::min( owned, 999L );
					}
					auto& o = extra.offers[id];
					o = { component, std::min( o.count + std::clamp( count, 0L, 999L ), 9999L ), price };   // read() takes 9999 at most
				}
			}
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
	giveStartParts();
	extra.mechs.clear();
	extra.wounds.clear();
	for ( std::size_t i = 0; i < inventory.size(); ++i )
		if ( inventory[i]->damage.any() ) extra.mechs.push_back( { static_cast<long>( i ), inventory[i]->getVariant()->saveKey(), inventory[i]->damage } );
	for ( const LogisticsPilot& p : pilots )
		if ( p.wounds > 0 && !p.isDead() ) extra.wounds[p.getFileName()] = p.wounds;
	// Keep the live shop keyed by the names in purchase FITs. Only the save uses stable IDs.
	auto saved = extra;
	saved.slots.clear();
	saved.profiles.clear();
	saved.refits.clear();
	for ( std::size_t i = 0; i < inventory.size(); ++i )
	{
		const auto entry = static_cast<long>( i );
		saved.slots[entry] = inventory[i]->getForceGroup();
		const auto* v = inventory[i]->getVariant();
		if ( v->saveKey() != v->getName() ) saved.profiles[entry] = v->saveKey();
	}
	for ( const auto& v : variants )
		if ( !v->isDesignerMech() && !v->baseProfile().empty() )
			saved.refits[v->getName()] = v->baseProfile();
		else if ( v->saveKey() != v->getName() )
			if ( auto node = saved.stock.extract( v->getName() ); node )
				saved.stock[v->saveKey()] += node.mapped();
	std::string body = mc2::extra::write( saved );
	return file.writeBlock( kBlock ) > 0 && file.write( reinterpret_cast<unsigned char*>( body.data() ), static_cast<unsigned long>( body.size() ) ) == static_cast<long>( body.size() );
}

void LogisticsData::readExtra( FitIniFile& file )
{
	extra = {};
	if ( !missionInfo->linear().saveExtra ) return;
	const auto raw = mc2::career::captureRaw( file, kBlock );
	if ( !raw || raw->empty() )
	{
		MC2_LOG(Core, Info, "campaign extra: {}; every unit is whole, every pilot well", raw ? "the save has no block" : "the save's block is too large");
		giveStartParts();
		return;
	}
	extra = mc2::extra::read( *raw );
	if ( partsByWeight() )
	{
		mc2::extra::Store bins;
		for ( const auto& [name, count] : extra.parts )
		{
			const LogisticsComponent* match = nullptr;
			if ( !name.starts_with( '@' ) )
				for ( const auto& c : components )
					if ( mc2::str::iequals( std::string_view( c.getName() ), name ) )
					{
						match = &c;
						break;
					}
			bins[match ? mc2::extra::partKey( match->getID() ) : name] += count;
		}
		extra.parts.swap( bins );
	}
	for ( const auto& v : variants )
	{
		if ( v->isDesignerMech() ) continue;
		const auto base = extra.refits.find( v->getName() );
		if ( base == extra.refits.end() ) continue;
		for ( const auto& design : variants )
			if ( design->isDesignerMech() && design->getChassis() == v->getChassis() && design->baseProfile() == base->second )
			{
				v->inheritProfile( *design );
				break;
			}
	}
	decltype(extra.stock) stock;
	for ( const auto& [key, count] : extra.stock )
	{
		const auto v = std::ranges::find_if( variants, [&](const auto& design) {
			return design->saveKey() != design->getName() && design->matchesKey( key );
		} );
		stock[v == variants.end() ? key : (*v)->getName()] += count;
	}
	extra.stock = std::move( stock );
	giveStartParts();   // a save made before the store has the parts of the start, once
}

void LogisticsData::applyExtra( const std::vector<LogisticsMech*>& entries )
{
	if ( !missionInfo->linear().saveExtra ) return;
	// No slot in a legacy save: keep the deployment inferred from its pilots.
	for ( const auto& [i, slot] : extra.slots )
		if ( i < std::ssize( entries ) && entries[i] && !footHidden( entries[i]->getVariant() ) )
		{
			entries[i]->setForceGroup( slot );
			if ( slot && isVehicleUnit( entries[i] ) && !entries[i]->getPilot() )
				entries[i]->setPilot( getVehiclePilot() );
		}
	int skipped = extra.bad;
	for ( const MechRow& row : extra.mechs )
	{
		LogisticsMech* m = row.entry < static_cast<long>( entries.size() ) ? entries[row.entry] : nullptr;
		if ( m && ( m->getVariant()->matchesKey( row.variant ) || mc2::str::iequals( m->getName(), row.variant ) ) ) m->damage = row.damage;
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
	if ( !mc2::net::completionPays( missionInfo->campaignOver() ) ) return 0;   // the campaign is over: no drop left to pay
	if ( !rate || deployedMechSnapshot.empty() ) return 0;   // a mission resumed from a checkpoint does not know what was dropped
	float tons = 0;
	for ( const DeployedMechSnapshot& s : deployedMechSnapshot )
		if ( s.pVariant ) tons += s.pVariant->getMaxWeight();
	return std::max( 0L, static_cast<long>( ( static_cast<float>( getMaxDropWeight() ) - tons ) / 5 ) ) * rate;
}

bool LogisticsData::partsByWeight() const { return missionInfo && missionInfo->linear().partStore && missionInfo->linear().saveExtra; }

void LogisticsData::giveStartParts()
{
	if ( !partsByWeight() || extra.partsGiven ) return;
	extra.partsGiven = true;
	std::string_view list = missionInfo->linear().startParts;
	while ( !list.empty() )
	{
		const auto end = std::min( list.find( ',' ), list.size() );
		std::string_view one = list.substr( 0, end );
		list.remove_prefix( std::min( end + 1, list.size() ) );
		while ( one.starts_with( ' ' ) ) one.remove_prefix( 1 );
		while ( one.ends_with( ' ' ) ) one.remove_suffix( 1 );
		long count = 0;
		const auto [after, error] = std::from_chars( one.data(), one.data() + one.size(), count );
		if ( error != std::errc() ) continue;
		std::string_view name = one.substr( static_cast<std::size_t>( after - one.data() ) );
		while ( name.starts_with( ' ' ) ) name.remove_prefix( 1 );
		const auto part = std::ranges::find_if( components, [name]( LogisticsComponent& c ) { return mc2::str::iequals( std::string_view( c.getName() ), name ); } );
		if ( part == components.end() ) MC2_LOG(Core, Warn, "campaign start parts: no part called {}", std::string( name ));
		else extra.parts[mc2::extra::partKey( part->getID() )] += std::clamp( count, 0L, 999L );
	}
}

std::optional<long> mc2::extra::Offer::charge( long balance ) const
{
	return charge( balance, mc2::rules::campaignToggle( "@infinite-money", mc2::gate::get<"MC2_CHEAT_INFINITE_MONEY">() ) );
}

std::string LogisticsData::buyPart( long id )
{
	auto it = extra.offers.find( id );
	if ( !partsByWeight() || it == extra.offers.end() || it->second.count <= 0 ) return "Sold out.";
	auto& o = it->second;
	auto part = getComponent( o.component );
	if ( !part ) return "Equipment unavailable.";
	const auto charge = o.charge( getCBills() );
	if ( !charge ) return "Insufficient funds.";
	// The save reader accepts at most 9999 pieces per bin. Reserve the
	// piece before debiting so a full shared bin cannot cost the player RP.
	auto& owned = extra.parts[mc2::extra::partKey( part->get().getID() )];
	if ( !mc2::extra::exchangeWeapon( owned, o.count, true ) ) return "No storage space.";
	missionInfo->decrementCBills( static_cast<int>( *charge ) );
	return {};
}

std::string LogisticsData::movePart( LogisticsMech* from, LogisticsMech* to, int id, long slot )
{
	if ( !partsByWeight() ) return "This campaign has no part store.";
	if ( ( from && isVehicleUnit( from ) ) || ( to && isVehicleUnit( to ) ) )
		return "Vehicle equipment is fixed.";
	if ( from == to ) return {};
	const auto found = std::ranges::find( components, id, &LogisticsComponent::getID );
	if ( found == components.end() ) return "Equipment unavailable.";
	auto* c = &*found;
	const auto key = mc2::extra::partKey( id );
	long x = -1, y = -1;
	if ( from )
	{
		long ids[64], xs[64], ys[64], count = 64;
		if ( 0 != from->getComponentsWithLocation( count, ids, xs, ys ) ) return "Nothing can be taken from this 'Mech.";
		if ( slot < 0 || slot >= count || ids[slot] != id ) return "Equipment changed.";
		x = xs[slot]; y = ys[slot];
	}
	const std::string name = c->getName();
	if ( !c->isWeapon() && !c->isElectronics() ) return std::format( "{} is fixed to the 'Mech.", name );
	const auto stored = extra.parts.find( key );
	if ( !from && ( stored == extra.parts.end() || stored->second < 1 ) ) return std::format( "The store has no {}.", name );
	const auto refusal = [&]( int why )
	{
		switch ( why )
		{
		case COMPONENT_TOO_HEAVY: return std::format( "Too heavy: {} tons free, needs {}", std::max( 0, static_cast<int>( to->getMaxWeight() ) - to->getWeight() ), std::lround( c->getWeight() ) );
		case ONLY_ONE_SENSOR_ALLOWED: return std::string( "Only one sensor" );
		case ONLY_ONE_ECM_ALLOWED: return std::string( "Only one ECM" );
		default: return std::format( "No room for {} on this 'Mech", name );
		}
	};
	// Both halves are tried on copies first: a refusal leaves everything where it was.
	if ( from )
		if ( LogisticsVariant probe( *from->getVariant() ); !probe.removeComponent( x, y ) ) return std::format( "{} cannot be taken out.", name );
	if ( to )
	{
		LogisticsVariant probe( *to->getVariant() );
		long px = -1, py = -1;
		if ( const int why = probe.addComponent( c, px, py ) ) return refusal( why );
	}
	// A 'Mech edits a variant of its own: a stock design is copied under a new name, so another 'Mech of the same design keeps its parts.
	const auto own = [this]( LogisticsMech* m )
	{
		LogisticsVariant* v = m->getVariant();
		if ( !v->isDesignerMech() && 1 == std::ranges::count_if( inventory, [v]( const auto& other ) { return other->getVariant() == v; } ) ) return v;
		std::string base = v->getName();
		if ( const auto at = base.rfind( " #" ); at != base.npos && base.find_first_not_of( "0123456789", at + 2 ) == base.npos ) base.resize( at );
		std::string next;
		for ( int n = 2; next.empty() || std::ranges::any_of( variants, [&]( const auto& other ) { return mc2::str::iequals( other->getName(), next ); } ); ++n ) next = base + " #" + std::to_string( n );
		auto copy = std::make_unique<LogisticsVariant>( *v );
		copy->setName( next );
		variants.push_back( std::move( copy ) );
		m->setVariant( variants.back().get() );
		return variants.back().get();
	};
	if ( from ) { if ( !own( from )->removeComponent( x, y ) ) return std::format( "{} cannot be taken out.", name ); }
	else --extra.parts[key];
	long px = -1, py = -1;
	if ( to && 0 == own( to )->addComponent( c, px, py ) ) return {};
	if ( to ) { ++extra.parts[key]; return std::format( "No room for {} on this 'Mech", name ); }   // not lost: the store has it
	++extra.parts[key];
	return {};
}

long LogisticsData::repairCost( const LogisticsMech& m ) const { return m.damage.cost( missionInfo->linear().repair ); }

std::string LogisticsData::tradeWeapon( int id, bool buy )
{
	if ( !missionInfo->linear().packageLab ) return "No weapon market.";
	const auto offer = extra.offers.find( id );
	auto c = getComponent( id );
	if ( !c || !c->get().isWeapon() || offer == extra.offers.end() || offer->second.component != id )
		return "Weapon unavailable.";
	const int price = c->get().getCost();
	if ( price <= 0 ) return "No price for this weapon.";
	if ( buy && getCBills() < price ) return "Insufficient funds.";
	const auto key = std::to_string( id );
	long have = extra.parts.contains( key ) ? extra.parts.at( key ) : 0;
	if ( !exchangeWeapon( have, offer->second.count, buy ) ) return "No stock or no storage space.";
	extra.parts[key] = have;
	addCBills( buy ? -price : price / 2 );
	return {};
}

std::string LogisticsData::saveRefit( LogisticsMech* unit, LogisticsVariant& draft )
{
	if ( !missionInfo->linear().packageLab || !unit ||
	     !std::ranges::any_of( inventory, [unit]( const auto& m ) { return m.get() == unit; } ) ||
	     unit->getVariant()->getChassis() != draft.getChassis() || !draft.getChassis()->getPackage() )
		return "Select a unit in your bay.";
	if ( const char* reason = draft.mechLabSaveRefusal() ) return reason;
	const auto weapons = []( LogisticsVariant& v ) {
		LogisticsComponent* items[64];
		long count = 64;
		std::vector<int> ids;
		if ( v.getComponents( count, items ) == 0 )
			for ( long i = 0; i < count; ++i ) if ( items[i]->isWeapon() ) ids.push_back( items[i]->getID() );
		return ids;
	};
	auto* old = unit->getVariant();
	const auto fitted = weapons( draft );
	if ( fitted.empty() ) return "Fit a weapon before saving.";
	auto stock = extra.parts;
	if ( !transferLoadout( stock, weapons( *old ), fitted ) ) return "The weapon inventory changed.";
	// Keep the same identity for subsequent edits of a private design.
	if ( !old->isDesignerMech() && std::ranges::count_if( inventory, [old]( const auto& m ) { return m->getVariant() == old; } ) == 1 )
	{
		if ( !old->restoreLocationRecord( draft.locationRecord() ) ) return "Invalid loadout.";
	}
	else
	{
		if ( std::ranges::count_if( variants, []( const auto& v ) { return !v->isDesignerMech(); } ) >= mc2::logistics_save::kMaxSavedVariants )
			return "No space for another saved design.";
		std::string name;
		for ( int n = 1; ; ++n )
		{
			name = std::format( "{} #{}", draft.getChassisDisplayName().substr( 0, 24 ), n );
			if ( std::ranges::none_of( variants, [&]( const auto& v ) { return mc2::str::iequals( name, v->getName() ); } ) ) break;
		}
		auto copy = std::make_unique<LogisticsVariant>( draft );
		copy->setName( name );
		variants.push_back( std::move( copy ) );
		unit->setVariant( variants.back().get() );
	}
	extra.parts.swap( stock );
	return {};
}
