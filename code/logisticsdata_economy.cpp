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
#include "../3rdparty/include/nlohmann/json.hpp"
#include <filesystem>
#include <fstream>

mc2::economy::Profile LogisticsData::economyProfile() const
{
	// The mounted campaign mod and the dependencies its OWN mod.json declares: empty for the stock campaign, and a player-selected
	// add-on (MC2_MOD_DEPS) never switches the economy on for a campaign that did not ask for it.
	static std::string cachedMod;
	static mc2::economy::Profile cached;
	static bool have = false;
	const std::string mod = PlayerFrontEnd::activeModId();
	if ( !have || mod != cachedMod )
	{
		cachedMod = mod;
		std::vector<std::string> deps;
		if ( !mod.empty() )
		{
			std::ifstream manifest( std::filesystem::path( "mods" ) / mod / "mod.json" );	// path-audit: loose-only; mod manifests are loose files.
			const auto json = nlohmann::json::parse( manifest, nullptr, false );
			if ( json.is_object() && json.contains( "dependencies" ) && json["dependencies"].is_array() )
				for ( const auto& dep : json["dependencies"] ) if ( dep.is_string() ) deps.push_back( dep.get<std::string>() );
		}
		cached = mc2::economy::profileFor( mod, deps );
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
	const long gained = static_cast<long>( rpLedger.sell( getResourcePoints() ) );
	if ( gained <= 0 )
		return 0;
	setResourcePoints( 0 );   // ledger only; the campaign balance changes when the mission is won
	if ( mc2_diag::tagRequested( "CAMPAIGN_ECONOMY" ) ) MC2_LOG(Core, Info, "[CAMPAIGN_ECONOMY] sold RP for {} C-Bills, pending {}", gained, rpLedger.pending);
	return gained;
}

long LogisticsData::buyResourcePoints()
{
	if ( !economyProfile().rpExchange )
		return 0;
	std::int64_t rp = 0;
	const std::int64_t spent = rpLedger.buy( getCBills(), rp );
	if ( rp <= 0 )
		return 0;
	setResourcePoints( getResourcePoints() + static_cast<long>( rp ) );
	if ( mc2_diag::tagRequested( "CAMPAIGN_ECONOMY" ) ) MC2_LOG(Core, Info, "[CAMPAIGN_ECONOMY] bought {} RP for {} C-Bills, pending {}", rp, spent, rpLedger.pending);
	return static_cast<long>( rp );
}
