// LogisticsData: the career adapter (GAMEPLAY-18.5): start a career company, offer the campaign's qualified missions, launch a contract.
// A career company plays a campaign the stock way: startCareer = startNewCampaign once; each contract launch = setCurrentMission on the
// mounted campaign, or setContractMission on the career's own (ALL MAPS, item 1060). The solo path (single-mission setup,
// which resets the roster) is never used, so pilots, mechs and C-bills carry over between missions; career.funds is a mirror of the
// logistics C-bills (owner pick 12-17 11:34, GAMEPLAY-18.1 B decision 1). Front end only: nothing here runs inside a mission.
#include "logisticsdata_internal.h"
#include "career_catalog.h"
#include "career_content.h"
#include "career_contracts.h"
#include "career_home.h"
#include "career_features.h"
#include "career_launch.h"
#include "career_roster.h"
#include "career_repair.h"
#include "career_salvage.h"
#include "career_travel.h"
#include "career_zones_game.h"
#include "file.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "save_staged.h"
#include "Platform/FileSystem.hpp"
#include "Platform/NativeFile.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <limits>

namespace {
// The company's save and its quick save, as they are written. The check for a free name asks for these very paths.
std::string companySavePath( const std::string& name )
{
	FullPathFileName path;
	path.init( savePath, name.c_str(), ".fit", true );
	return std::string( path );
}
std::string companyQuickPath( const std::string& name ) { return std::string( savePath ) + PATH_SEPARATOR + name + ".ims"; }
// The name of a company's save files. Taken = a save or a quick save of that name exists, or the folder cannot be asked.
std::string newSaveName( std::string_view company )
{
	return mc2::career::freeSaveName( company, []( const std::string& name ) {
		for ( const auto& path : { companySavePath( name ), companyQuickPath( name ) } )
		{
			std::error_code ec;
			if ( std::filesystem::exists( path, ec ) || ec ) return true;   // path-audit: loose-only; the player's save folder
		}
		return false;
	} );
}
std::optional<std::string> readGameText( const char* path )
{
	File file;
	if ( file.open( path ) != NO_ERR ) return std::nullopt;
	std::string bytes( file.fileSize(), '\0' );
	const long got = bytes.empty() ? 0 : file.read( reinterpret_cast<MemoryPtr>( bytes.data() ), static_cast<long>( bytes.size() ) );
	file.close();
	if ( got != static_cast<long>( bytes.size() ) ) return std::nullopt;
	return bytes;
}
// The zones and the calendar come from the game's files once; a refused file leaves the four home systems and the shipped calendar in place.
void ensureZonesWorld()
{
	static bool read = false;
	if ( std::exchange( read, true ) ) return;
	const auto home = readGameText( "data/career/sector/home.fit" );
	const auto clock = readGameText( "data/career/clock.fit" );
	const std::string why = !home ? "data/career/sector/home.fit cannot be read" : !clock ? "data/career/clock.fit cannot be read" : mc2::career::zg::setWorld( *home, *clock );
	if ( !why.empty() ) MC2_LOG(Core, Warn, "[CAREER v1] event=zones_world_fallback reason=\"{}\"", why);
}
const char* orderName( mc2::career::Order order )
{
	return order == mc2::career::Order::allMaps ? "all_maps" : order == mc2::career::Order::random ? "random" : "campaign";
}
}  // namespace

std::string LogisticsData::quickSavePath()
{
	// Never fall back to the stock quicksave when an imported company has no free slot.
	if ( instance && !mc2::career::quickSaveAllowed( instance->career.active(), instance->hubSavePath() ) ) return {};
	return companyQuickPath( instance ? mc2::career::quickSaveName( instance->career ) : std::string( mc2::career::stockQuickSave ) );
}

// What the running company's contracts are qualified against: its campaign, and the mod mounted with it (none for the home campaign).
mc2::career::Ground LogisticsData::careerGround() const
{
	namespace cr = mc2::career;
	if ( career.order == cr::Order::allMaps ) return { {}, std::string( cr::homeCampaign ) };
	return { PlayerFrontEnd::activeModId(), missionInfo ? cr::campaignStem( getCampaignName() ) : std::string() };
}

mc2::career::RosterFacts LogisticsData::careerRoster()
{
	mc2::career::RosterFacts r;
	for ( auto& pilot : pilots )
		if ( pilot.isAvailable() ) r.pilots.push_back( pilot.getFileName() );
	for ( const auto& mech : inventory )
	{
		if ( footHidden( mech->getVariant() ) ) continue;   // hidden foot infantry stays in the save but is no unit of the company
		LogisticsPilot* pilot = mech->getPilot();
		r.mechs.push_back( std::format( "{}/{}", mech->getName(), pilot ? pilot->getFileName() : std::string( "-" ) ) );
	}
	r.cbills = getCBills();
	r.sort();
	return r;
}

std::string LogisticsData::startCareer( std::string company, const mc2::rules::GameRules& rules, mc2::career::Order order, std::string_view chosen, bool zones )
{
	namespace cr = mc2::career;
	if ( career.active() ) return "a career is already running in this save";
	if ( !careerRaw.empty() || careerRawLost ) return "this save holds career data this build cannot read; it is kept unchanged";
	if ( company.empty() || !cr::textOk( company ) ) return "the company name cannot be saved";
	const auto ground = cr::mountedGround( order, chosen );
	if ( !ground ) return ground.error();
	if ( order == cr::Order::allMaps )
	{
		if ( PlayerFrontEnd::activeModId() != ground->mod ) return "a campaign mod is still mounted over the base game";
		if ( cr::baseMaps().listed.empty() ) return "no map can be played alone; see the log";
	}
	else if ( cr::approvedSources( cr::qualifyMounted( *ground ) ).empty() ) return "no mission of the campaign " + ground->campaign + " can be offered; see the log";
	std::string saveName = newSaveName( company );
	if ( saveName.empty() ) return "no save name is free for this company; delete an old career save";
	// startNewCampaign clears career + careerRaw (a new campaign is a new save) and sets the campaign's opening roster and C-bills.
	if ( !startNewCampaign( ground->campaign.c_str(), false, &rules ) ) return "the campaign " + ground->campaign + " could not be started";
	setRules( rules );
	if ( !career.start( std::move( company ), getCBills(), order ) ) return "the company could not be started";
	career.saveName = std::move( saveName );
	// A random or ALL MAPS company has no opening mission that supplies authored units: it starts with the stock lance, or is not started.
	if ( career.order != cr::Order::campaign && !ensureCareerRoster() )
	{
		career = {};
		return "the company could not be started: the campaign has no pilot and mech to build a starting lance from";
	}
	{
		auto trial = career;
		ensureZonesWorld();
		cr::runStarted( cr::features, trial, { ground->campaign, career.order, zones && order == cr::Order::allMaps } );
		if ( !cr::stepSafe( career, trial ) )
		{
			career = {};
			return "the company could not be started: a career feature changed the money, the day or the phase";
		}
		career = std::move( trial );
	}
	const auto roster = careerRoster();
	MC2_LOG(Core, Info, "[CAREER v1] event=start company=\"{}\" campaign={} order={} seed={} pilots={} mechs={} cbills={}", career.company,
		ground->campaign, orderName( career.order ), career.seed, roster.pilots.size(), roster.mechs.size(), roster.cbills);
	saveHubTransaction();
	return {};
}

// GAMEPLAY-18.3 r6: the starter lance for a random or ALL MAPS company: the cheapest stock BattleMechs, each seated with a pilot that is alive and free,
// and put in the force group. The campaign's purchase file may list no pilot at all (Carver V's opening purchase file does not), so a pilot
// the campaign has not made available joins as a default pilot of the company (the hired-pilot set: it stays on the roster and in the save).
// Idempotent: the grant is planned first, and when it cannot make the roster deployable nothing is changed.
bool LogisticsData::ensureCareerRoster()
{
	namespace cr = mc2::career;
	if ( !cr::needsStarterLance( career.order, careerRoster() ) ) return true;
	std::vector<LogisticsPilot*> crew;   // available pilots first, then default pilots in roster order
	std::vector<LogisticsPilot*> spare;
	for ( auto& pilot : pilots )
	{
		if ( pilot.isDead() ) continue;   // dead pilots are never seated
		const bool seated = std::any_of( inventory.begin(), inventory.end(),
			[&]( const auto& m ) { LogisticsPilot* p = m->getPilot(); return p && p->getID() == pilot.getID(); } );
		if ( seated ) continue;
		if ( pilot.isAvailable() ) crew.push_back( &pilot );
		else if ( !hiredPilots.contains( pilot.getFileName() ) ) spare.push_back( &pilot );
	}
	crew.insert( crew.end(), spare.begin(), spare.end() );
	std::vector<cr::VariantFact> facts;
	for ( const auto& v : variants )
		facts.push_back( { v->getCost(), v->getChassis() && v->getChassis()->isVehicle(), v->isAvailable() && !footHidden( v.get() ) } );   // hidden foot infantry is never granted
	const auto plan = cr::planStarterGrant( career.order, careerRoster(), facts, crew.size() );
	if ( plan.empty() )
	{
		MC2_LOG(Core, Warn, "[CAREER v1] event=starter_lance_unavailable variants={} free_pilots={}", facts.size(), crew.size());
		return false;
	}
	long granted = 0;
	for ( const std::size_t at : plan )
	{
		LogisticsPilot* pilot = crew[static_cast<std::size_t>( granted )];
		if ( !pilot->isAvailable() )
		{
			pilot->setAvailable( true );
			hiredPilots.insert( pilot->getFileName() );
		}
		addMechToInventory( variants[at].get(), pilot, 0 );   // 0 = not in a force group yet
		LogisticsMech* mech = inventory.back().get();
		if ( canAddMechToForceGroup( mech ) ) addMechToForceGroup( mech, static_cast<int>( granted ) + 1 );   // force group slots start at 1
		++granted;
	}
	MC2_LOG(Core, Info, "[CAREER v1] event=starter_lance granted={} variants={}", granted, facts.size());
	return cr::rosterDeployable( careerRoster() );
}

// The hub's board-entry check, called every frame the board is drawn: cheap when the roster is deployable, and a grant that found nothing
// to seat is not retried (or logged) again until a pilot, a mech or an availability changed (a hire, a settlement, a load).
bool LogisticsData::careerBoardEntry()
{
	namespace cr = mc2::career;
	if ( !career.active() || career.order == cr::Order::campaign ) return true;   // campaign order: the authored opening mission supplies its units
	if ( cr::rosterDeployable( careerRoster() ) ) return true;
	std::string facts = std::format( "{}|{}", inventory.size(), std::count_if( variants.begin(), variants.end(), []( const auto& v ) { return v->isAvailable(); } ) );
	for ( const auto& pilot : pilots )
		facts += std::format( "|{}{}{}", pilot.getFileName(), pilot.bAvailable ? 'a' : '-', pilot.isDead() ? 'd' : '-' );
	const std::size_t signature = std::hash<std::string>{}( facts );
	if ( starterFailedSig && *starterFailedSig == signature ) return false;
	const bool ok = ensureCareerRoster();
	starterFailedSig = ok ? std::nullopt : std::optional<std::size_t>( signature );
	return ok;
}

std::string LogisticsData::acceptCareerContract( const mc2::career::Contract& offer )
{
	namespace cr = mc2::career;
	if ( std::string why = cr::firstRefusal( cr::features, career, offer ); !why.empty() ) return why;
	if ( cr::zg::isZones( career ) ) zoneOffers();   // the zones and the maps the signing step reads
	auto trial = career;
	if ( !trial.accept( offer ) ) return "this contract can no longer be picked";
	const auto frozen = trial;   // accept moves the phase itself; the steps must leave it there
	cr::runSigned( cr::features, trial, offer );
	if ( !cr::stepSafe( frozen, trial ) ) return "this contract can no longer be picked";
	career = std::move( trial );
	MC2_LOG(Core, Info, "[CAREER v1] event=contract_accepted id={} mission={}", offer.id, offer.source.mission);
	saveHubTransaction();
	return {};
}

std::string LogisticsData::cancelCareerContract()
{
	namespace cr = mc2::career;
	auto trial = career;
	if ( !trial.cancel() ) return "no frozen contract can be dropped now";
	const auto dropped = trial;
	cr::runCancelled( cr::features, trial );
	if ( !cr::stepSafe( dropped, trial ) ) return "no frozen contract can be dropped now";
	career = std::move( trial );
	MC2_LOG(Core, Info, "[CAREER v1] event=contract_cancelled next_id={}", career.nextId);
	saveHubTransaction();
	return {};
}

std::vector<mc2::career::Contract> LogisticsData::careerOffers()
{
	namespace cr = mc2::career;
	if ( !career.active() || !missionInfo ) return {};
	// Never offer what the roster cannot deploy; a mission that quickstarts its own authored units (PlayLogistics = FALSE) needs none.
	// Pure read: the starter grant runs at start and on board entry only.
	const bool deployable = cr::rosterDeployable( careerRoster() );
	const auto shown = [&]( std::vector<cr::Contract> board ) { cr::runOffers( cr::features, career, board ); return board; };
	if ( career.order == cr::Order::allMaps ) return shown( deployable ? homeOffers() : std::vector<cr::Contract>{} );
	const auto catalog = cr::approvedSources( cr::qualifyMounted( careerGround() ) );
	if ( career.order == cr::Order::random ) return shown( deployable ? cr::RandomContractGenerator( catalog ).offers( career ) : std::vector<cr::Contract>{} );   // GAMEPLAY-18.12
	std::vector<std::string> available;
	const char* names[64];
	long count = 64;
	if ( getAvailableMissions( names, count ) == 0 )   // bounds-checked: empty once the campaign is over
		for ( long i = 0; i < count && i < 64; ++i )
			if ( names[i] && missionInfo->isMissionOpen( names[i] ) ) available.emplace_back( names[i] );   // not a finale the campaign still hides
	// A campaign company past the opening (won, or no longer offered by the campaign: an older save's won list can be empty) that lost every
	// mech or pilot is still offered its next contract: that mission plays logistics, as in the stock campaign (the mech bay's BUY follows the
	// mission's PlayPurchasing: off for acb_carver_02-04, on from 05).
	const bool pastOpening = cr::hasWon( career, cr::openingMission ) ||
		std::ranges::none_of( available, []( std::string_view m ) { return mc2::str::iequals( m, cr::openingMission ); } );
	// A reloaded save clamps the campaign group, so a completed company would be offered its last mission again: a won mission is never offered.
	auto board = cr::CampaignOrderGenerator( catalog, available ).offers( career );
	if ( !deployable && !pastOpening )
		std::erase_if( board, []( const cr::Contract& c ) { return !mc2::str::iequals( c.source.mission, cr::openingMission ); } );
	std::erase_if( board, [&]( const cr::Contract& c ) { return cr::hasWon( career, c.source.mission ); } );
	return shown( std::move( board ) );
}

// ALL MAPS: three maps, one of them at least of the base game, each qualified as it is on the disk now (the FIT and PAK digests are made for
// these three only).
std::vector<mc2::career::ZoneOffer> LogisticsData::zoneOffers()
{
	namespace cr = mc2::career;
	ensureZonesWorld();
	double lightest = std::numeric_limits<double>::max();
	for ( const auto& mech : inventory )
		if ( !isVehicleUnit( mech.get() ) ) lightest = std::min( lightest, static_cast<double>( mech->getMaxWeight() ) );
	if ( lightest == std::numeric_limits<double>::max() ) lightest = 0;   // no mech owned (vehicles only): no weight limit, the board entry grants the lance
	auto maps = cr::baseMaps().listed;
	const auto& packs = cr::packMaps().listed;   // empty until the background read is done
	maps.insert( maps.end(), packs.begin(), packs.end() );
	auto& world = cr::zg::world();
	world.maps = std::move( maps );
	world.lightest = lightest;
	return cr::zg::board( career ).offers;
}

std::vector<mc2::career::Contract> LogisticsData::homeOffers()
{
	namespace cr = mc2::career;
	std::vector<cr::Contract> drawn;
	if ( cr::zg::isZones( career ) )
		for ( auto& offer : zoneOffers() ) drawn.push_back( std::move( offer.contract ) );
	else
	{
		double lightest = std::numeric_limits<double>::max();
		for ( const auto& mech : inventory )
			if ( !isVehicleUnit( mech.get() ) ) lightest = std::min( lightest, static_cast<double>( mech->getMaxWeight() ) );
		if ( lightest == std::numeric_limits<double>::max() ) lightest = 0;   // no mech owned (vehicles only): no weight limit, the board entry grants the lance
		auto maps = cr::baseMaps().listed;
		const auto& packs = cr::packMaps().listed;   // empty until the background read is done
		maps.insert( maps.end(), packs.begin(), packs.end() );
		drawn = cr::allMapsBoard( career, maps, lightest );
	}
	std::vector<cr::Contract> board;
	for ( auto& offer : drawn )
	{
		const auto fresh = offer.source.mod.empty() ? cr::qualifyMountedMission( careerGround(), offer.source.mission )
			: cr::qualifyPackMap( offer.source.mod, offer.source.mission );
		if ( !fresh.source.approved )
		{
			MC2_LOG(Core, Warn, "[CAREER v1] event=offer_dropped mod={} mission={} reason=\"{}\"", offer.source.mod.empty() ? "-" : offer.source.mod,
				offer.source.mission, fresh.reason);
			continue;
		}
		offer.source.fingerprint = fresh.source.fingerprint;
		offer.source.approved = true;
		board.push_back( std::move( offer ) );
	}
	return board;
}

std::string LogisticsData::launchCareerContract()
{
	namespace cr = mc2::career;
	if ( career.phase != cr::Phase::ready || !career.contract ) return "no contract is ready to launch";
	const std::string mission = career.contract->source.mission;
	const auto fresh = cr::qualifyMountedMission( careerGround(), mission );
	// Random order (GAMEPLAY-18.12): any qualified mission the company has not won is on offer, in any campaign stage. ALL MAPS: a map comes
	// back when nearly everything is won, so the picked one is always on offer.
	const bool random = career.order == cr::Order::random;
	const bool allMaps = career.order == cr::Order::allMaps;
	const bool offered = allMaps || ( random ? !cr::hasWon( career, mission ) : missionInfo && missionInfo->isMissionOpen( mission.c_str() ) );
	if ( auto why = cr::launchRefusal( career, fresh.source, offered ); !why.empty() )
	{
		MC2_LOG(Core, Warn, "[CAREER v1] event=launch_refused mission={} reason=\"{}\" qualify=\"{}\"", mission, why, fresh.reason);
		return why;
	}
	const auto before = careerRoster();
	if ( !( allMaps ? setContractMission( mission ) : random ? setCurrentMissionAnyStage( mission.c_str() ) : setCurrentMission( mission.c_str() ) ) )
		return allMaps ? "the map cannot be opened" : "the campaign refused the mission";
	if ( !career.launch( fresh.source ) ) return "the contract could not be launched";
	const auto after = careerRoster();
	const bool kept = cr::rosterKept( before, after );
	MC2_LOG(Core, Info, "[CAREER v1] event=launch mod={} mission={} fingerprint={} contract={}", fresh.source.mod.empty() ? "-" : fresh.source.mod, mission,
		fresh.source.fingerprint, career.contract->id);
	MC2_LOG(Core, Info, "[CAREER v1] event=roster pilots={} mechs={} cbills_before={} cbills={} kept={}", after.pilots.size(),
		after.mechs.size(), before.cbills, after.cbills, kept ? 1 : 0);
	if ( !kept ) MC2_LOG(Core, Error, "[CAREER v1] event=roster_changed mission={}: a career launch must never reset the company", mission);
	return {};
}

// GAMEPLAY-18.14 (C6): the damage the player's BattleMechs took, read at mission end (Logistics::start(log_RESULTS), before
// setMissionCompleted; the mission's objects still exist). Read-only on the sim.
std::vector<mc2::career::MechDamage> LogisticsData::careerMechDamage()
{
	std::vector<mc2::career::MechDamage> out;
	if ( !Team::home || !Commander::home ) return out;
	for ( long i = 0; i < Team::home->getRosterSize(); ++i )
	{
		MoverPtr mover = Team::home->getMover( i );
		if ( !mover || mover->getObjectClass() != BATTLEMECH || mover->getCommanderId() != Commander::home->getId() ) continue;
		mc2::career::MechDamage d;
		for ( int a = 0; a < mover->numArmorLocations; ++a )
			d.armorLost += std::max( 0.0, static_cast<double>( mover->armor[a].maxArmor ) - static_cast<double>( mover->armor[a].curArmor ) );
		for ( int b = 0; b < mover->numBodyLocations; ++b )
			d.structureLost += std::max( 0.0, static_cast<double>( mover->body[b].maxInternalStructure ) -
				static_cast<double>( mover->body[b].curInternalStructure ) );
		out.push_back( d );
	}
	return out;
}

void LogisticsData::careerDebrief( bool won )
{
	namespace cr = mc2::career;
	if ( career.phase != cr::Phase::deployed || !career.contract ) return;   // not a career mission, or already debriefed
	const std::string played = getCurrentMission();
	const auto damage = careerMechDamage();
	const long repair = cr::repairFee( damage );
	const auto result = cr::debriefResult( career, played, won, repair );
	const long id = career.contract->id;
	if ( !career.finish( id, result ) )
	{
		MC2_LOG(Core, Error, "[CAREER v1] event=debrief_refused contract={} played={}", id, played);
		return;
	}
	// The home campaign's next contract is another mission: drop weight bought for this one is spent, also when it was lost.
	if ( !result.won && isHomeCampaign() ) missionInfo->clearDropWeight();
	MC2_LOG(Core, Info, "[CAREER v1] event=debrief contract={} mission={} played={} won={} mechs={} fees={} cbills={}", id,
		career.contract->source.mission, played, result.won ? 1 : 0, damage.size(), result.fees, getCBills());
}

// The debrief is saved by Logistics::start(log_RESULTS) once the mission end is whole (campaign completion, objective pay, recovered survivors),
// not left to MissionResults::end (it saves only with a last mission: none before the first win or after a load).
void LogisticsData::careerDebriefSave()
{
	if ( career.phase == mc2::career::Phase::debrief && career.contract ) saveHubTransaction();
}

std::string LogisticsData::settleCareer()
{
	namespace cr = mc2::career;
	if ( career.phase != cr::Phase::debrief || !career.contract ) return "no contract is waiting to settle";
	// The campaign already paid this mission's objectives into the C-bills (setMissionCompleted). The contract's own pay and fees (both
	// 0 in career B) go into the same ledger once, here; career.funds then mirrors the ledger (B decision 1: one money source).
	const long id = career.contract->id;
	const long before = getCBills();
	if ( cr::zg::isZones( career ) ) zoneOffers();   // the settling step draws the board before and after: it needs the zones and the maps
	// The steps see the payout and the fees apart; the net is made after them, and the ALL MAPS floor (repairs take what is there, never more) last.
	const long delta = cr::netDelta( career, cr::runPay( cr::features, career, cr::contractPay( career ) ), before );
	auto trial = career;
	if ( !trial.settle( id, before + delta ) ) return "the contract cannot be settled: a save bound would be passed";
	const auto settledOnly = trial;
	cr::runSettled( cr::features, trial, { id, career.result.won, delta, trial.day } );
	if ( !cr::stepSafe( settledOnly, trial ) ) return "the contract cannot be settled: a career feature changed the money, the day or the phase";
	if ( delta > 0 ) addCBills( static_cast<int>( delta ) );
	else if ( delta < 0 ) decrementCBills( static_cast<int>( -delta ) );
	if ( getCBills() != trial.funds )
	{
		if ( delta > 0 ) decrementCBills( static_cast<int>( delta ) );   // the ledger refused the balance: put it back, settle nothing
		else if ( delta < 0 ) addCBills( static_cast<int>( -delta ) );
		MC2_LOG(Core, Error, "[CAREER v1] event=settle_refused contract={} cbills={} delta={}", id, getCBills(), delta);
		return "the contract could not be settled";
	}
	career = std::move( trial );
	MC2_LOG(Core, Info, "[CAREER v1] event=settle contract={} won={} delta={} cbills_before={} cbills={} funds={} day={} reputation={}", id,
		career.result.won ? 1 : 0, delta, before, getCBills(), career.funds, career.day, career.reputation);
	saveHubTransaction();
	return {};
}

std::vector<LogisticsPilot*> LogisticsData::careerHirable()
{
	namespace cr = mc2::career;
	if ( career.phase != cr::Phase::board && career.phase != cr::Phase::settled ) return {};
	return hirablePilots();   // empty unless the campaign economy has the Pilot Hire rule (MCO / mco-compat)
}

std::string LogisticsData::hireCareerPilot( std::string_view fileName )
{
	namespace cr = mc2::career;
	// GAMEPLAY-18.13 (C5). The campaign economy hires (hirePilot takes the fee from the C-bills once); career.funds mirrors the ledger.
	LogisticsPilot* pilot = nullptr;
	for ( LogisticsPilot* p : hirablePilots() )
		if ( p->getFileName() == fileName ) pilot = p;
	const long before = getCBills();
	if ( auto why = cr::hireRefusal( career, pilot != nullptr, pilot ? hireCostOf( *pilot ) : 0, before ); !why.empty() ) return why;
	const auto paid = hirePilot( *pilot );
	if ( !paid ) return "the pilot could not be hired";
	if ( !cr::mirrorFunds( career, getCBills() ) )
		MC2_LOG(Core, Error, "[CAREER v1] event=mirror_refused pilot={} cbills={}", fileName, getCBills());
	MC2_LOG(Core, Info, "[CAREER v1] event=hire pilot={} cost={} cbills_before={} cbills={} funds={}", fileName, *paid, before, getCBills(),
		career.funds);
	saveHubTransaction();
	return {};
}

std::vector<mc2::career::VehicleSale> LogisticsData::careerVehicleSales()
{
	namespace cr = mc2::career;
	std::vector<cr::VehicleSale> out;
	if ( career.phase != cr::Phase::board && career.phase != cr::Phase::settled ) return out;
	for ( const auto& [name, n] : vehicleStock.held )
	{
		const auto variant = getVariant( name.c_str() );
		if ( n > 0 && variant && !footHidden( &variant->get() ) ) out.push_back( { name, n, cr::vehicleSalePrice( variant->get().getCost(), rules().salvage ) } );
	}
	return out;
}

std::vector<LogisticsMech*> LogisticsData::careerSpareMechs()
{
	namespace cr = mc2::career;
	std::vector<LogisticsMech*> out;
	if ( career.phase != cr::Phase::board && career.phase != cr::Phase::settled ) return out;
	for ( const auto& mech : inventory )
		if ( !footHidden( mech->getVariant() ) && !mech->getForceGroup() && !isVehicleUnit( mech.get() ) && mech.get() != currentlyModifiedMech ) out.push_back( mech.get() );
	return out;
}

std::string LogisticsData::sellCareerVehicle( std::string_view name )
{
	namespace cr = mc2::career;
	// GAMEPLAY-18.15 (C7). One stockpiled vehicle for half its salvage cost, paid into the C-bills once; funds mirror.
	const auto sales = careerVehicleSales();
	const auto it = std::find_if( sales.begin(), sales.end(), [&]( const cr::VehicleSale& s ) { return s.name == name; } );
	const long before = getCBills();
	const long price = it != sales.end() ? it->price : 0;
	if ( auto why = cr::saleRefusal( career, it != sales.end(), price, before ); !why.empty() ) return why;
	if ( !vehicleStock.take( name ) ) return "the company does not hold this";
	addCBills( static_cast<int>( price ) );
	if ( !cr::mirrorFunds( career, getCBills() ) )
		MC2_LOG(Core, Error, "[CAREER v1] event=mirror_refused item={} cbills={}", name, getCBills());
	MC2_LOG(Core, Info, "[CAREER v1] event=sale kind=vehicle item={} price={} cbills_before={} cbills={} funds={}", name, price, before,
		getCBills(), career.funds);
	saveHubTransaction();
	return {};
}

std::string LogisticsData::sellCareerMech( std::string_view variantName )
{
	namespace cr = mc2::career;
	// GAMEPLAY-18.15 (C7). A spare mech through the stock sellMech (its stock price, paid once); funds mirror.
	LogisticsMech* spare = nullptr;
	for ( LogisticsMech* m : careerSpareMechs() )
		if ( m->getName() == variantName ) spare = m;
	const long before = getCBills();
	const long price = spare ? spare->getCost() : 0;
	if ( auto why = cr::saleRefusal( career, spare != nullptr, price, before ); !why.empty() ) return why;
	if ( !sellMech( spare ) ) return "the mech could not be sold";
	if ( !cr::mirrorFunds( career, getCBills() ) )
		MC2_LOG(Core, Error, "[CAREER v1] event=mirror_refused item={} cbills={}", variantName, getCBills());
	MC2_LOG(Core, Info, "[CAREER v1] event=sale kind=mech item={} price={} cbills_before={} cbills={} funds={}", variantName,
		getCBills() - before, before, getCBills(), career.funds);
	saveHubTransaction();
	return {};
}

std::string LogisticsData::travelCareer( std::string_view to )
{
	namespace cr = mc2::career;
	// GAMEPLAY-18.10 (C2). The jump fee leaves the logistics C-bills once; career.funds mirrors them (B decision 1).
	const long before = getCBills();
	if ( auto why = cr::travelRefusal( career, to, before ); !why.empty() ) return why;
	const auto route = cr::findRoute( career.location, to );
	const std::string from = career.location;
	decrementCBills( static_cast<int>( route->cost ) );
	if ( !cr::travel( career, to, getCBills() ) )
	{
		addCBills( static_cast<int>( route->cost ) );   // refused after the fee: put it back, move nothing
		MC2_LOG(Core, Error, "[CAREER v1] event=travel_refused from={} to={} cbills={}", from, to, getCBills());
		return "the jump could not be made";
	}
	MC2_LOG(Core, Info, "[CAREER v1] event=travel from={} to={} days={} cost={} cbills_before={} cbills={} funds={} day={}", from, to,
		route->days, route->cost, before, getCBills(), career.funds, career.day);
	saveHubTransaction();
	return {};
}

// The save's file stem: the company's own, picked at its start. A company from a save of an older build gets one at its first save; its old
// files stay as they are. "" = no name is free.
std::string LogisticsData::hubSavePath()
{
	if ( career.active() && career.saveName.empty() ) career.saveName = newSaveName( career.company );
	return career.saveName;
}

std::string LogisticsData::careerSaveFile()
{
	const std::string name = hubSavePath();
	return name.empty() ? name : companySavePath( name );
}

// Every hub transaction saves itself when it succeeds (the UI cannot forget one); a failed write leaves hubSaveFailed set for the window to tell.
void LogisticsData::saveHubTransaction()
{
	hubSaveFailed = !autosaveCareerHub();
}

// A hub transaction (settlement, jump, hire, sale) is saved the moment it succeeds: the hub's menu has Save disabled, so quitting after it
// would lose it. MissionResults::end saves a career here too. Staged, so a failed write keeps the previous save.
bool LogisticsData::autosaveCareerHub()
{
	if ( !career.active() || isSingleMission() || MPlayer ) return false;
	const std::string saveName = hubSavePath();
	if ( saveName.empty() )
	{
		MC2_LOG(Core, Error, "[CAREER v1] event=hub_autosave_failed reason=\"no free save name\"");
		return false;
	}
	const std::string path = companySavePath( saveName );
	mc2::platform::CreateSaveDirectory( savePath );
	FitIniFile file;
	const bool saved = mc2::saveStaged( path,
		[&]( const auto& scratch ) { return NO_ERR == file.createWithCase( scratch.c_str() ); },
		[&]() { return save( file ); },
		[&]() { file.close(); return !file.writeFailed(); },
		[]( const auto& from, const auto& to ) { return mc2::platform::ReplaceNativeFile( from, to ); },
		[]( const auto& scratch ) { mc2::platform::RemovePath( scratch.c_str() ); } );
	if ( saved ) MC2_LOG(Core, Info, "[CAREER v1] event=hub_autosave file={}", path);
	else MC2_LOG(Core, Warn, "[CAREER v1] event=hub_autosave_failed file={}", path);
	return saved;
}
