#include "game_rules.h"
// LogisticsData: components, mech purchase and sale, force groups, inventory lists and the vehicle pilot (with the infinite-money cheat gate).
// Declared in the class headers; shared names in logisticsdata_internal.h.
#include "logisticsdata_internal.h"
#include "purchase_catalog.h"
#include "inifile.h"
#include <algorithm>
#include <cstdint>
#include <format>


// Interactive cheat gates -- read once at startup, default OFF (unset = nullptr = false)
// The launcher writes this into launcher_env.json, which main() applies after static initialization, so it
// is read at first use rather than in a namespace-scope initializer.
static bool cheatInfiniteMoney() { const bool on = mc2::rules::campaignToggle("@infinite-money", mc2::gate::get<"MC2_CHEAT_INFINITE_MONEY">()); return on; }


int LogisticsData::getAvailableComponents( LogisticsComponent** pComps, int& maxCount )
{
	ensureMechBayDataLoaded("getAvailableComponents");
	int retVal = 0;

	int i = 0;
	for (auto & component : components)
		{
			if ( component.isAvailable()  )
			{
				if ( i < maxCount )
					pComps[i]	= &component;	
				else 
					retVal = NEED_BIGGER_ARRAY;
				++i;

				
			}
		}

	maxCount = i;

	return retVal; 

}
int	LogisticsData::getAllComponents( LogisticsComponent** pComps, int& maxCount )
{
	int retVal = 0;
	
	int i = 0;
	for (auto & component : components)
		{
			if ( i < maxCount )
					pComps[i]	= &component;	
				else 
					retVal = NEED_BIGGER_ARRAY;
				++i;
		}

	maxCount = static_cast<int>(std::ssize(components));

	return retVal; 
}




int LogisticsData::vehiclesInInventory() const
{
	int n = 0;
	for ( const auto& mech : inventory )
		if ( mech->getVariant() && mech->getVariant()->getChassis()->isVehicle() && !footHidden( mech->getVariant() ) ) ++n;   // hidden foot infantry is not counted
	return n;
}

bool LogisticsData::campaignSells( const LogisticsVariant* pVar ) const
{
	if ( !pVar || !missionInfo )
		return false;
	const char* files[1024];
	long fileCount = 1024;
	missionInfo->getAllPurchaseFiles( files, fileCount );
	fileCount = std::min( fileCount, 1024L );
	// What a technology reward grants is sold too (updateAvailability applies these files after the campaign's own).
	long grantedCount = 0;
	missionInfo->getAdditionalPurachaseFiles( nullptr, grantedCount );
	std::vector<const char*> granted( static_cast<size_t>( grantedCount > 0 ? grantedCount : 0 ) );
	missionInfo->getAdditionalPurachaseFiles( granted.data(), grantedCount );
	std::vector<const char*> all( files, files + fileCount );
	all.insert( all.end(), granted.begin(), granted.end() );
	fileCount = static_cast<long>( all.size() );
	// The file names alone do not tell two campaigns apart (TangoMaster and MC2X-TCE list the same purchase paths and sell different chassis):
	// the cache is keyed on the campaign too, and every rebuild of missionInfo (a mod-layer switch, a load) clears it.
	std::string key = missionInfo->getCampaignName() + "|";
	for ( long i = 0; i < fileCount; ++i )
		key += std::string( all[i] ) + ";";
	if ( key != campaignSoldKey )
	{
		// Read once per campaign: every chassis its purchase files sell ([Mechs] MechN = chassis file stem).
		campaignSoldKey = key;
		campaignSoldStems.clear();
		for ( long i = 0; i < fileCount; ++i )
		{
			FitIniFile file;
			if ( NO_ERR != file.open( all[i] ) || NO_ERR != file.seekBlock( "Mechs" ) )
				continue;
			for ( int m = 0; m < 255; ++m )
			{
				char name[255];
				if ( NO_ERR != file.readIdString( std::format( "Mech{}", m ).c_str(), name, 254 ) )
					break;
				campaignSoldStems.insert( mc2::str::ascii_lower( std::string( name ) ) );
			}
		}
	}
	return campaignSoldStems.contains( mc2::str::ascii_lower( std::filesystem::path( pVar->getFileName() ).stem().string() ) );
}

bool LogisticsData::footHidden( const LogisticsVariant* pVar ) const
{
	return pVar && mc2::rules::footHidden( pVar->getChassis()->isFoot(), pVar->getChassis()->isFoot() && campaignSells( pVar ) );
}

int LogisticsData::getPurchasableMechs( LogisticsVariant** array, int& count )
{
	ensureMechBayDataLoaded("getPurchasableMechs");
	long retVal = 0;
	long arraySize = count;

	count = 0;
	int vehiclesListed = 0;
	for (auto & variant : instance->variants)
	{
		if ( mc2purchase::listed( variant->isAvailable(), mc2purchase::neverSold( mc2purchase::unitTable(), std::filesystem::path(variant->getFileName()).stem().string() ),
				variant->getChassis()->isVehicle(), rules().purchaseVehicles, variant->authored ) && !footHidden( variant.get() ) && inStock( variant.get() ) )
		{
			if ( count >= arraySize )
			{
				retVal =  NEED_BIGGER_ARRAY; // keep counting
			}
			else
			{
				array[count] = variant.get();
			}

			(count)++;	
			if ( variant->getChassis()->isVehicle() ) ++vehiclesListed;
		}
	}

	static int s_lastListed = -1, s_lastVehicles = -1;
	if ( count != s_lastListed || vehiclesListed != s_lastVehicles )
	{
		mc2::fmt::print_out( "[PURCHASE_LIST] listed={:d} vehicles={:d} purchaseVehicles={:d}\n", mc2::fmt::as_i32( count ), mc2::fmt::as_i32( vehiclesListed ), mc2::fmt::as_i32( rules().purchaseVehicles ? 1 : 0 ) );
		s_lastListed = count; s_lastVehicles = vehiclesListed;
	}
	return retVal;

}




std::expected<void, int> LogisticsData::purchaseMech( LogisticsVariant* pVariant )
{
	if ( !pVariant )
		return std::unexpected(-1);
	if ( !mc2purchase::purchasable(pVariant->getChassis()->isVehicle(), rules().purchaseVehicles, pVariant->authored) || footHidden( pVariant ) || !inStock( pVariant ) )
		return std::unexpected(INVALID_ID);

	int RP = pVariant->getCost();

	if ( cheatInfiniteMoney() || missionInfo->getCBills() - RP >= 0 )
	{
		int count = instance->createInstanceID( pVariant );
		instance->inventory.push_back( std::make_unique<LogisticsMech>( pVariant, count ) );
		if ( !cheatInfiniteMoney() )
			missionInfo->decrementCBills( pVariant->getCost() );
		if ( missionInfo->linear().stock ) --extra.stock[pVariant->getName()];
		return {};
	}

	return std::unexpected(NOT_ENOUGH_RESOURCE_POINTS);
}

std::expected<void, int> LogisticsData::canPurchaseMech( LogisticsVariant* pVar )
{
	if ( !pVar )
		return std::unexpected(INVALID_ID);
	if ( !mc2purchase::purchasable(pVar->getChassis()->isVehicle(), rules().purchaseVehicles, pVar->authored) || footHidden( pVar ) || !inStock( pVar ) )
		return std::unexpected(INVALID_ID);

	if ( cheatInfiniteMoney() )
		return {};

	int RP = pVar->getCost();

	if ( missionInfo->getCBills() - RP >= 0 )
	{
		return {};
	}

	return std::unexpected(NOT_ENOUGH_RESOURCE_POINTS);

}



bool LogisticsData::repair( LogisticsMech& m, std::string_view system, int percent )
{
	const auto left = m.damage.repaired( system, percent );
	const long cost = m.damage.cost( campaignInfo().linear().repair, left );
	if ( !cheatInfiniteMoney() )
	{
		if ( cost > getCBills() ) return false;
		decrementCBills( static_cast<int>( cost ) );
	}
	m.damage = left;
	return true;
}

long LogisticsData::repairAll()
{
	long long total = 0;
	for ( LogisticsMech* m : getInventory() )
		if ( m->damage.any() ) total += repairCost( *m );
	if ( !cheatInfiniteMoney() && total > getCBills() ) return static_cast<long>( std::min<long long>( total, 2'000'000'000LL ) );	// too little money: nothing is repaired and nothing is paid
	for ( LogisticsMech* m : getInventory() )
		if ( m->damage.any() ) repair( *m );
	return 0;
}

std::expected<void, int> LogisticsData::sellMech( LogisticsMech* pVar, bool playerSale )
{
	if ( !pVar )
		return std::unexpected(-1);
	if ( playerSale && missionInfo->keepsLastUnit() && instance->getInventory().size() <= 1 )	// the units the player sees: hidden foot infantry is not one to keep
		return std::unexpected(-1);	// "Keep at least one unit."

	// Newest first: the last copy of the variant that is not in the force group is the one that is sold.
	for ( auto iter = instance->inventory.rbegin(); iter != instance->inventory.rend(); ++iter )
	{
		if ( (*iter)->getForceGroup() )
			continue;
		if ( (*iter)->getVariant() == pVar->getVariant() )
		{
			const std::string shelf = (*iter)->getVariant()->getName();
			if ( instance->currentlyModifiedMech == iter->get() )
				instance->cancelMechModfications();
			// The unit the player picked gives its damage to the copy that goes: the pages' pointers to the older copies stay good.
			if ( iter->get() != pVar && !pVar->getForceGroup() && std::ranges::any_of( inventory, [&]( const auto& m ) { return m.get() == pVar; } ) ) std::swap( (*iter)->damage, pVar->damage );
			int cost = static_cast<int>( std::max( 0L, (*iter)->getCost() - repairCost( **iter ) ) );	// a damaged unit is worth its repair less
			(*iter)->setPilot( nullptr );
			instance->inventory.erase( std::next( iter ).base() );

			missionInfo->incrementCBills( cost );
			if ( missionInfo->linear().stock ) ++extra.stock[shelf];	// a unit sold goes back on the shelf
			return {};
		}
	}

	return std::unexpected(-1);
}

std::expected<void, int> LogisticsData::removeVariant( mc2::czstring varName )
{
	if ( !varName )
		return std::unexpected(-1);

	LogisticsVariant* pVar = nullptr;

	const std::string wanted = mc2::str::from_c( varName );
	if ( (currentlyModifiedMech && mc2::str::iequals( currentlyModifiedMech->getName(), wanted )) ||
		 (oldVariant && mc2::str::iequals( oldVariant->getName(), wanted )) )
		return std::unexpected(-1);

    auto vIter = variants.begin();
	for ( ; vIter != variants.end(); ++vIter )
	{
		if ( mc2::str::iequals( (*vIter)->getName(), wanted ) )
		{
			pVar = vIter->get();
			break;
		}
	}

	if ( !pVar )
	{
		return std::unexpected(INVALID_VARIANT);
	}

    
	for ( auto iter = instance->inventory.rbegin(); iter != instance->inventory.rend(); ++iter )
	{
		if ( (*iter)->getVariant() == pVar )
		{
			return std::unexpected(VARIANT_IN_USE);
		}
	}

	variants.erase( vIter );

	return {};
}



int LogisticsData::createInstanceID( LogisticsVariant* pVar )
{
	int count = -1;
	for (auto & iter : inventory)
	{
		if ( pVar->getVariantID() == iter->getVariantID() ) 
		{
			int tmp = iter->getInstanceID();
			count = std::max(count, tmp);
		}
	}
	return count + 1;
}

std::optional<std::reference_wrapper<LogisticsVariant>> LogisticsData::getVariant( int ID )
{
	for (auto & variant : variants)
	{
		if ( variant->getID() == (ID & 0x00ffffff) )
		{
			return *variant;
		}
	}

	if ( instance->currentlyModifiedMech && ID == instance->currentlyModifiedMech->getID() )
		return *instance->currentlyModifiedMech->getVariant();

	return std::nullopt;
}

std::optional<std::reference_wrapper<LogisticsMech>> LogisticsData::getMech( int ID )
{
	for (auto & iter : inventory)
	{
		if ( iter->getID() == ID )
			return *iter;
	}

	return std::nullopt;
}




std::expected<void, int> LogisticsData::addMechToForceGroup( LogisticsMech* pMech, int slot )
{
	if ( !pMech )
		return std::unexpected(-1);

	if ( slot > 12 )
		return std::unexpected(-1);

	if ( pMech->getForceGroup() == slot )
		return {};

	if ( pMech && !pMech->getForceGroup() )
	{
		pMech->setForceGroup( slot );
		return {};
	}
	else // find another of the same variant
	{

		auto pNewMech = getMechWithoutForceGroup( pMech );
		if ( pNewMech )
		{
			pNewMech->get().setForceGroup( slot );
			return {};
		}
	}
	return std::unexpected(-1);
}

std::expected<void, int> LogisticsData::removeMechFromForceGroup( int slot )
{
	for (auto & iter : inventory)
	{
		if ( iter->getForceGroup() == slot )
		{
			iter->setForceGroup( 0 );
			iter->setPilot( nullptr );
			return {};
		}
	}

	return std::unexpected(-1);

}

std::optional<std::reference_wrapper<LogisticsMech>> LogisticsData::getMechWithoutForceGroup( LogisticsMech* pMech )
{
	if ( !pMech->getForceGroup() )
		return *pMech;

	for (auto & iter : inventory)
		{
			if ( iter->getVariant() == pMech->getVariant() && !iter->getForceGroup() )
			{
				return *iter;
				
			}
		}
	
	return std::nullopt;
}
std::expected<void, int> LogisticsData::removeMechFromForceGroup( LogisticsMech* pMech, bool bRemovePilot )
{
	if ( !pMech )
		return std::unexpected(-1);

	if ( pMech && pMech->getForceGroup() )
	{
		pMech->setForceGroup( 0 );
		// no mechs in inventory have pilots
		if ( bRemovePilot )
			pMech->setPilot( nullptr );
		return {};
	}

	// find similar one
	for (auto & iter : inventory)
	{
		if ( iter->getVariant() == pMech->getVariant() && iter->getForceGroup() )
		{
			iter->setForceGroup( 0 );

			if ( bRemovePilot )
				pMech->setPilot( nullptr );

			return {};
		}
	}
	return std::unexpected(-1);
}

std::optional<std::reference_wrapper<LogisticsPilot>> LogisticsData::getFirstAvailablePilot()
{
	ensureMechBayDataLoaded("getFirstAvailablePilot");
	for ( auto iter = pilots.begin(); iter != pilots.end(); ++iter )
	{
		 bool bIsUsed = false;
		 for ( auto mIter = inventory.begin(); mIter != inventory.end(); ++mIter )
		 {
			LogisticsPilot* pPilot = (*mIter)->getPilot();
			if ( pPilot && pPilot->getID() == (*iter).getID() )
			{
				bIsUsed = true;
				break;
			}
		 }
		 if ( !bIsUsed && (*iter).isAvailable() )
		 {
			 return *iter;
		 }
	}

	return std::nullopt;

}

//---------------------------------------------------------------------------
// VEHICLE-AUTO-PILOT-1: a deployed unit is a vehicle/support unit (not a BattleMech)
// when its object type class != BATTLEMECH_TYPE. Bridge: chassis fitID -> ObjectType.
bool LogisticsData::isVehicleUnit( LogisticsMech* pMech )
{
	// Logistics-safe vehicle detection (NO ObjectManager->loadObjectType -- objTypeManager
	// is null at the logistics/pilot-ready screen and crashes, objmgr.cpp:4049).
	if ( !pMech || !pMech->getVariant() )
		return false;
	// The chassis carries a logistics-safe vehicle flag, computed once from CSV-visible
	// signals in LogisticsChassis::init (objTypeManager is null here so the real object class
	// is unavailable). Covers both registry vehicles and force-group support units / copters.
	const LogisticsChassis* ch = pMech->getVariant()->getChassis();
	return ( ch && ch->isVehicle() );
}

//---------------------------------------------------------------------------
// Shared standard vehicle pilot (PMWScout, resolved via VFS from the cveg dep's
// data/missions/warriors). Assigned to deployed vehicles so they satisfy the launch
// pilot-requirement without consuming a roster mech-pilot, and so they deploy with a
// vehicle pilot file. setAvailable(false) keeps it out of the AVAILABLE PILOTS list.
// Lazily created + cached; null if the file does not resolve (campaign without cveg)
// -> the vehicle stays unpiloted, no worse than before.
LogisticsPilot* LogisticsData::getVehiclePilot()
{
	if ( !vehiclePilotTried )
	{
		vehiclePilotTried = true;
		auto p = std::make_unique_for_overwrite<LogisticsPilot>();
		char nm[] = "PMWScout";
		if ( !p->init( nm ) )
		{
			p.reset();
		}
		else
		{
			p->setAvailable( false );
		}
		vehiclePilot = std::move(p);
	}
	return vehiclePilot.get();
}


LogisticsData::MechList	LogisticsData::getForceGroup()
{
	ensureMechBayDataLoaded("getForceGroup");
	MechList newList;
	int count = 0;

	for ( auto iter = inventory.begin(); iter != inventory.end(); ++iter )
	{
		if ( count > 11 )
			break;

		if ( (*iter)->getForceGroup() )
		{
			newList.push_back( iter->get() );
			count++;
		}
	}
	return newList;
}

LogisticsData::MechList	LogisticsData::getInventory()
{
	ensureMechBayDataLoaded("getInventory");
	MechList snapshot;
	snapshot.reserve( inventory.size() );
	// Hidden foot infantry from an old save stays in the raw inventory (and the save) but is never shown, sold or deployed.
	for ( const auto& mech : inventory )
		if ( !footHidden( mech->getVariant() ) )
			snapshot.push_back( mech.get() );
	return snapshot;
}


void	LogisticsData::addMechToInventory( LogisticsVariant* pVar, LogisticsPilot* pPilot, int ForceGroup,
										  bool bSubtractPts)
{
	if ( pVar )
	{
		int count = instance->createInstanceID( pVar );
		auto mech = std::make_unique<LogisticsMech>( pVar, count );
		LogisticsMech* pMech = mech.get();
		inventory.push_back( std::move(mech) );
		pMech->setForceGroup( ForceGroup );
		if ( pPilot && !pPilot->isDead() )
			pMech->setPilot( pPilot );
		if ( ForceGroup > -1 && ForceGroup < 13 )
			pMech->setForceGroup( ForceGroup );
		if ( bSubtractPts )
			missionInfo->decrementCBills( pMech->getCost() );
	}
}
void	LogisticsData::addMechToInventory( LogisticsVariant* pVar, int addToForceGroup, 
										  LogisticsPilot* pPilot,
										  unsigned long baseColor,
										  unsigned long highlight1,
										  unsigned long highlight2 )
{
	if ( pVar )
	{
		int count = instance->createInstanceID( pVar );
		auto mech = std::make_unique<LogisticsMech>( pVar, count );
		LogisticsMech* pMech = mech.get();
		inventory.push_back( std::move(mech) );
		pMech->setColors( baseColor, highlight1, highlight2 );
		// Foot infantry the campaign does not sell (a recovered or authored unit) is kept in the inventory and the save like a loaded one:
		// no force group, no pilot (the pilot's name is kept for the save).
		if ( footHidden( pVar ) )
		{
			if ( pPilot ) pMech->keepPilotKey( pPilot->getFileName() );
			return;
		}
		if ( addToForceGroup > -1 && addToForceGroup < 13 )
			pMech->setForceGroup( addToForceGroup );
		if ( pPilot && !pPilot->isDead() )
			pMech->setPilot( pPilot );
		return;
	}
	else
	{
		gosASSERT(!"couldn't add the mech to the inventory" );
	}
}

std::optional<std::reference_wrapper<LogisticsVariant>> LogisticsData::getVariant( mc2::czstring pCSVFileName, int VariantNum )
{
	const std::string lowerCase = mc2::str::ascii_lower( mc2::str::from_c( pCSVFileName ) );
	for (auto & variant : variants)
	{
		if ( variant->getFileName().find( lowerCase ) != std::string::npos
			&& ((variant->getVariantID()>>16)&0xff) == VariantNum )
		{
			return *variant;
		}
	}

	return std::nullopt;
}
