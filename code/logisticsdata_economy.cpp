// LogisticsData: the campaign economy of the Magic builds (MCO fees and pilot hiring, MC2X/MCO RP <-> C-Bills).
// Rules and rounding live in campaign_economy.h (unit tested); this file only reads the roster and moves the money.
#include "logisticsdata.h"
#include "logisticspilot.h"
#include "logisticsmech.h"
#include "campaign_economy.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../mclib/campaign_mods.h"

mc2::economy::Profile LogisticsData::economyProfile() const
{
	// The mounted campaign mod and its add-on layers (MC2_MOD_DEPS): empty for the stock campaign, whatever add-ons it mounts.
	static std::string cachedMod, cachedDeps;
	static mc2::economy::Profile cached;
	static bool have = false;
	const std::string mod = PlayerFrontEnd::activeModId(), deps = PlayerFrontEnd::activeModDeps();
	if ( !have || mod != cachedMod || deps != cachedDeps )
	{
		cachedMod = mod;
		cachedDeps = deps;
		cached = mc2::economy::profileFor( mod, mc2::mods::split( deps ) );
		have = true;
	}
	return cached;
}

long LogisticsData::projectedSalaries()
{
	long total = 0;
	for ( LogisticsMech* mech : getForceGroup() )
		if ( !isVehicleUnit( mech ) )
			if ( const LogisticsPilot* p = mech->getPilot() )
				total += static_cast<long>( mc2::economy::pilotSalary( p->getGunnery(), p->getPiloting() ) );
	return total;
}

long LogisticsData::projectedMaintenance()
{
	long total = 0;
	for ( LogisticsMech* mech : getForceGroup() )
		if ( !isVehicleUnit( mech ) )
			total += static_cast<long>( mc2::economy::mechMaintenance( mech->getCost() ) );
	return total;
}

std::vector<LogisticsPilot*> LogisticsData::hirablePilots()
{
	std::vector<LogisticsPilot*> out;
	if ( !economyProfile().pilotHiring )
		return out;
	for ( auto& pilot : pilots )
		if ( !pilot.bAvailable && !pilot.isDead() && !hiredPilots.contains( pilot.getFileName() ) )
			out.push_back( &pilot );
	return out;
}

long LogisticsData::hireCostOf( const LogisticsPilot& pilot ) const
{
	return static_cast<long>( mc2::economy::hireCost( mc2::economy::pilotSalary( pilot.getGunnery(), pilot.getPiloting() ) ) );
}

std::optional<long> LogisticsData::hirePilot( LogisticsPilot& pilot )
{
	if ( !economyProfile().pilotHiring || pilot.bAvailable || pilot.isDead() )
		return std::nullopt;
	const long cost = hireCostOf( pilot );
	if ( cost > getCBills() )
		return std::nullopt;
	decrementCBills( static_cast<int>( cost ) );
	pilot.setAvailable( true );
	hiredPilots.insert( pilot.getFileName() );
	if ( mc2_diag::tagRequested( "CAMPAIGN_ECONOMY" ) ) MC2_LOG(Core, Info, "[CAMPAIGN_ECONOMY] hired {} for {} C-Bills, balance {}", pilot.getName(), cost, getCBills());
	return cost;
}

long LogisticsData::sellResourcePoints()
{
	if ( !economyProfile().rpExchange )
		return 0;
	const long gained = static_cast<long>( mc2::economy::cbillsForRp( getResourcePoints() ) );
	if ( gained <= 0 )
		return 0;
	setResourcePoints( 0 );
	addCBills( static_cast<int>( gained ) );
	if ( mc2_diag::tagRequested( "CAMPAIGN_ECONOMY" ) ) MC2_LOG(Core, Info, "[CAMPAIGN_ECONOMY] sold RP for {} C-Bills, balance {}", gained, getCBills());
	return gained;
}

long LogisticsData::buyResourcePoints()
{
	if ( !economyProfile().rpExchange )
		return 0;
	std::int64_t rp = 0;
	const std::int64_t spent = mc2::economy::buyChunk( getCBills(), rp );
	if ( rp <= 0 )
		return 0;
	decrementCBills( static_cast<int>( spent ) );
	setResourcePoints( getResourcePoints() + static_cast<long>( rp ) );
	if ( mc2_diag::tagRequested( "CAMPAIGN_ECONOMY" ) ) MC2_LOG(Core, Info, "[CAMPAIGN_ECONOMY] bought {} RP for {} C-Bills, balance {}", rp, spent, getCBills());
	return static_cast<long>( rp );
}
