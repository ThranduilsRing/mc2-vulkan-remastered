#include "../mclib/campaign_mod_catalogue.h"
#include "campaign_extra_game.h"
// LogisticsData: removeMechsInForceGroup, pilot ranking, the campaign save writer, the roster reset and the mech / pilot / variant lookups.
// Declared in the class headers; shared names in logisticsdata_internal.h.
#include "../GameOS/gameos/gos_render.h"
#include "pilot_pick.h"
#include "rules_switch.h"
#include "career_archive.h"
#include "career_contracts.h"
#include "logistics_save_version.h"
#include "mechlab_loc_layout.h"
#include "package_chassis.h"
#include "equipment_registry.h"
#include "logisticsdata_internal.h"
#include "content_error.h"
#include "mc2fmt.h"
#include "save_exactness.h"
#include "mc2str.h"
#include "objective_text.h"
#include "purchase_catalog.h"
#include "inventory_restore.h"
#include "economy_rules.h"
#include "menu_save.h"
#include "campaign_state_line.h"
#include "net/match_end.h"
#include "net/runtime.h"
#include "objective_script_bridge.h"
#include "gvehicl.h"
#include "objmgr.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/utils/mc2log.h"

#include <optional>
#include <algorithm>
#include <climits>
#include <filesystem>
#include <format>
#include <map>


void LogisticsData::removeMechsInForceGroup()
{
	// End the edit while its mech is alive; snapshots must retain the owned variant.
	if ( currentlyModifiedMech && currentlyModifiedMech->getForceGroup() )
		cancelMechModfications();

	// Capture {variantName, pVariant*} for every deployed mech BEFORE deletion.
	// pVariant is owned by the variants list, not by LogisticsMech, so the pointer
	// survives the delete below and can be used by setMissionCompleted() as a fallback
	// for mod-purchased variants whose name is absent from the loaded variants list.
	deployedMechSnapshot.clear();
	long deployedSalaries = 0, deployedMaintenance = 0;
	bool anyDeployed = false;
	for ( auto si = inventory.begin(); si != inventory.end(); ++si )
	{
		if ( (*si)->getForceGroup() )
		{
			anyDeployed = true;
			if ( !isVehicleUnit( si->get() ) )
			{
				deployedMaintenance += mc2::economy::mechMaintenance( (*si)->getCost() );
				if ( const LogisticsPilot* p = (*si)->getPilot() )
					deployedSalaries += mc2::economy::pilotSalary( p->getGunnery(), p->getPiloting() );
			}
			DeployedMechSnapshot snap;
			snap.variantName = (*si)->getName(); // a copy: variantName == LogisticsVariant::getName()
			snap.pVariant    = (*si)->getVariant();
			snap.fitID       = (*si)->getFitID();
				if ( const LogisticsPilot* p = (*si)->getPilot() )
					snap.pilotFile = p->getFileName();
			deployedMechSnapshot.push_back( snap );
		}
	}

	if ( anyDeployed )
	{
		pendingSalaries = deployedSalaries;       // charged when the mission completes (setMissionCompleted)
		pendingMaintenance = deployedMaintenance;
	}

	if ( !std::ssize(inventory) )
		return;
	// Newest first: the mechs of the force group are deleted from the back of the inventory forward.
	for ( auto iter = inventory.end(); iter != inventory.begin(); )
	{
		--iter;
		if ( (*iter)->getForceGroup() )
		{
			iter = inventory.erase( iter );
		}
	}
}

void LogisticsData::recoverDeployedVehicle(long fitID, bool survives, int& forceGroup)
{
	for (auto& snap : deployedMechSnapshot)
	{
		if (snap.recovered || snap.fitID != fitID || !snap.pVariant ||
			!snap.pVariant->getChassis()->isVehicle()) continue;
		snap.recovered = true;
		if (survives)
			addMechToInventory(snap.pVariant, forceGroup++, getVehiclePilot(),
				prefs.baseColor, prefs.highlightColor, prefs.highlightColor);
		break;
	}
}

// A pilot already flying a live mech (by name). VIEWER builds never see the pool.
static bool pilotInLiveMech(LogisticsPilot& p)
{
#ifndef VIEWER
	return MechWarrior::warriorInUse(const_cast<char*>(p.getName().c_str()));
#else
	(void)p;
	return true;
#endif
}

std::optional<std::reference_wrapper<const std::string>> LogisticsData::getBestPilot( long mechWeight )
{
	ensureMechBayDataLoaded("getBestPilot");

	// Selection lives in pilot_pick.h (selectPoolPilot) so the unit tier runs the same code.
	LogisticsPilot* chosen = selectPoolPilot<LogisticsPilot>(pilots, pilotInLiveMech,
		[this, mechWeight](LogisticsPilot* a, LogisticsPilot* b) { return comparePilots(a, b, mechWeight); });
	if (!chosen)
	{
		mc2::content::error(mc2::content::Kind::MissionData, "pilots", "getBestPilot: no available pilot not already in a mech");
		return std::nullopt;
	}
	return std::cref(chosen->getFileName());   // the pilots list outlives the caller's use
}

bool		LogisticsData::gotPilotsLeft()
{
	ensureMechBayDataLoaded("gotPilotsLeft");
	return poolHasUnusedPilot<LogisticsPilot>(pilots, pilotInLiveMech);
}

int LogisticsData::comparePilots( LogisticsPilot* p1, LogisticsPilot* p2, long weight )
{
	if ( p1->isUsed() )
		return -1;
	else if ( p2->isUsed() )
		return 1;

		for ( auto mIter = instance->inventory.begin(); mIter != instance->inventory.end(); ++mIter )
		 {
			LogisticsPilot* pPilot = (*mIter)->getPilot();
			if ( pPilot )
			{
				if ( pPilot->getID() == p1->getID()  )
					return -1;
				else if ( pPilot->getID() == p2->getID() )
					return 1;
			}
		 }



	if ( p1->getRank() > p2->getRank() )
		return 1;

	else if ( p1->getRank() < p2->getRank() )
		return -1;

	// need to check specialty skill text for weight, not really done yet

	else if ( p2->getGunnery() > p1->getGunnery() )
		return -1;

	else if ( p1->getGunnery() > p2->getGunnery() )
		return 1;

	else if ( p1->getPiloting() > p2->getPiloting() )
		return 1;

	else if ( p2->getPiloting() > p1->getPiloting() )
		return -1;

	return 0;


}

void saveCampaignGlobalVars(int (&out)[16]);   // ablmc2_roster.cpp (mission.h)

long	LogisticsData::save( FitIniFile& file, bool afterMission )
{
	const graphics::HangLoadScope saveLoad;	// the menus save inside an ordinary frame: a slow volume is no hang
	// A roster the loader refuses (a count past the cap) is never written: the staged writer keeps the previous save.
	long customVariants = 0;
	for (const auto& variant : variants)
		if (!variant->isDesignerMech()) ++customVariants;
	if ( !mc2::logistics_save::savedCountsWritable( static_cast<long>(std::ssize(pilots)), static_cast<long>(std::ssize(inventory)), static_cast<long>(hiredPilots.size()), customVariants ) )
	{
		MC2_LOG(Io, Error, "logistics: {} pilots, {} inventory entries, {} hired pilots (cap {}), {} custom variants (cap {}); save refused, the previous save is kept",
			std::ssize(pilots), std::ssize(inventory), hiredPilots.size(), mc2::logistics_save::kMaxSavedCount, customVariants, mc2::logistics_save::kMaxSavedVariants);
		return BAD_WRITE_ERR;
	}
	int variantCount = 0;
	bool revisedLayout = false;   // a saved variant on a layout-revised package chassis: older builds must refuse this save
	// save the player created variants
	for ( auto vIter = variants.begin(); vIter != variants.end(); ++vIter )
		{
			if ( !(*vIter)->isDesignerMech() )
			{
				const mc2pkg::PackageChassis* pkg = (*vIter)->getChassis()->getPackage();
				revisedLayout |= mc2::logistics_save::layoutRevised( pkg ? pkg->layoutRev : 1 );
				if (const long rc = (*vIter)->save(file, variantCount); rc != 0) return rc;
				variantCount++;
			}
		}

	file.writeBlock( "Version" );
	file.writeIdLong( "VersionNumber", mc2::logistics_save::saveVersionFor( revisedLayout ) );

	file.writeBlock( "General" );


	if ( afterMission ) file.writeIdLong( "AfterMissionSave", 1 );
	file.writeIdLong( "VariantCount", variantCount );
	file.writeIdLong( "PilotCount", static_cast<long>(std::ssize(pilots)) );
	file.writeIdLong( "InventoryCount", static_cast<long>(std::ssize(inventory)) );
	file.writeIdBoolean( "FirstTimeResults", MissionResults::FirstTimeResults);
	// Campaign economy (code/campaign_economy.h): the fees of the deployed mission and the pilots hired from the pool. Absent in older saves.
	if ( pendingSalaries || pendingMaintenance )
	{
		file.writeIdLong( "PendingSalaries", pendingSalaries );
		file.writeIdLong( "PendingMaintenance", pendingMaintenance );
	}
	if ( mc2::rules::g_savingMission ) scriptMoney.save( file );   // only an in-mission save keeps the held script money
	rpLedger.save( file );   // the unsettled in-mission RP exchange: the RP it moved is in the same save
	if ( !hiredPilots.empty() )
	{
		file.writeIdLong( "HiredPilotCount", static_cast<long>(hiredPilots.size()) );
		long hiredIndex = 0;
		for ( const std::string& hired : hiredPilots )
			file.writeIdString( std::format( "HiredPilot{}", hiredIndex++ ).c_str(), hired.c_str() );
	}
	// The mod layers this campaign runs under: loading it under other layers mounts these in-session first (mainmenu reads them
	// from [General]). Written before missionInfo->save, which ends in its own [AdditionalPurchaseFiles]/[GameRules] blocks.
	file.writeIdString( "ActiveMod", PlayerFrontEnd::saveModField( PlayerFrontEnd::activeModId() ).c_str() );
	file.writeIdString( "ModDeps", PlayerFrontEnd::saveModField( mc2::mods::dependencies(PlayerFrontEnd::activeModDeps(), rules().mods, mc2::mods::catalogue("mods")) ).c_str() );
	// Only this playthrough may replace its after-mission saves.
	if ( !mc2::campaignPlaythrough.empty() ) file.writeIdString( "Playthrough", mc2::campaignPlaythrough.c_str() );

	// save the campaign info
	missionInfo->save( file, mc2::career::homeSaveLabel( career ) );

	int pilotCount = 0;
	// save the pilots
	for ( auto pIter = pilots.begin(); pIter != pilots.end(); ++pIter )
		{
			(*pIter).save( file, pilotCount++ );
		}

	// The vehicle stockpile (an absent block loads as empty).
	file.writeBlock( "VehicleStockpile" );
	file.writeIdLong( "Kinds", static_cast<long>(vehicleStock.held.size()) );
	{
		int kind = 0;
		for ( const auto& [name, n] : vehicleStock.held )
		{
			char key[32];
			mc2::fmt::to_buf( key, "Name{:d}", mc2::fmt::as_i32(kind) );
			file.writeIdString( key, name.c_str() );
			mc2::fmt::to_buf( key, "Count{:d}", mc2::fmt::as_i32(kind) );
			file.writeIdLong( key, n );
			++kind;
		}
	}

	int mechCount = 0;
	// save the inventory
	for ( auto mIter = inventory.begin(); mIter != inventory.end(); ++mIter )
		{
			if ( !footHidden( (*mIter)->getVariant() ) ) (*mIter)->keepPilotKey( {} );   // a unit shown since the load has no stale key to write
			else if ( std::ranges::any_of( inventory, [&]( const auto& other ) { return !isVehicleUnit( other.get() ) && other->getPilot() && mc2::str::iequals( other->getPilot()->getFileName(), (*mIter)->getKeptPilotKey() ); } ) )
				(*mIter)->keepPilotKey( {} );   // a roster pilot a deployed mech holds now: a second holder in the file would take it from that mech at the next load (vehicles all hold the shared vehicle pilot and never go through the pilot loop)
			(*mIter)->save( file, mechCount++ );
		}

	if ( !saveExtra( file ) ) return BAD_WRITE_ERR;
	{
		int vars[16];
		saveCampaignGlobalVars( vars );
		mc2::save::writeCampaignVars( file, vars );
	}
	if ( file.writeFailed() ) return BAD_WRITE_ERR;   // a refused or short write above (the sub-saves' results are not returned)

	switch (mc2::career::save(file, career, careerRaw, careerRawLost))
	{
		case mc2::career::Save::io_error: return BAD_WRITE_ERR;
		// The last load found a career block too large to keep: this save would be the first without it and would replace its only copy.
		case mc2::career::Save::raw_lost: MC2_LOG(Io, Error, "career: the loaded save's [Career] block could not be kept; save refused, the previous save is kept"); return BAD_WRITE_ERR;
		// Fable save review M2: a save without the career block would replace the previous save (which may hold the last valid
		// career) and silently end the career on disk. Refuse the whole save; saveStaged keeps the previous file.
		case mc2::career::Save::invalid: MC2_LOG(Io, Error, "career: the in-memory career violates the save invariants; save refused, the previous save is kept"); return BAD_WRITE_ERR;
		default: break;
	}
	if ( file.writeFailed() ) return BAD_WRITE_ERR;
	// An in-mission save embeds this FIT in a mission file: only campaign saves are reported.
	if ( !mc2::rules::g_savingMission ) printCampaignState( "saved", *this, inventory, pilots );
	return 0;
}

// WHAT: returns the roster to what a cold start has (stock pilots, designer variants, nothing owned). WHY: a campaign start, a save load and a
// single mission each rebuilt only part of it, so a player variant, a deployed-mech snapshot (raw pointers into the variants erased here) or a layout note
// of the previous session reached the next one. A mod-layer switch rebuilds the whole catalog first (reloadForModLayers), so pilots.csv here re-reads the mounted set.
void LogisticsData::resetCampaignRoster()
{
	clearInventory();
	extra = {};
	vehicleStock.held.clear();
	deployedMechSnapshot.clear();
	layoutNotes.clear();
	hiredPilots.clear();   // a new roster owes its hiring fees again
	clearPilots();
	initPilots();
	clearVariants();
	MC2_LOG(Io, Info, "logistics: roster reset pilots={} variants={} inventory={}", std::ssize( pilots ), std::ssize( variants ), std::ssize( inventory ));
}

void LogisticsData::noteRulesSwitch()
{
	const std::string restored = std::exchange( loadNotice, std::string() );	// load(): mechs dropped or on the stock loadout
	long removed = 0, moved = 0, refund = 0;
	std::string names;
	int shown = 0;
	for ( const LayoutNote& n : layoutNotes )
	{
		moved += n.report.moved;
		refund += n.refund;
		for ( const LogisticsVariant::DroppedComponent& d : n.report.dropped )
		{
			++removed;
			if ( shown < 3 && names.find( d.name ) == std::string::npos )
			{
				names += ( shown++ ? ", " : "" ) + d.name;
			}
		}
	}
	if ( !removed && !moved )
		loadNotice = "Rules changed. Every mech still fits its loadout.";
	else
		loadNotice = std::format( "Rules changed. {} part(s) no longer fit or exist and were removed{}{}{}{}.", removed,
			names.empty() ? "" : " (", names, names.empty() ? "" : ")",
			moved ? std::format( "; {} part(s) were moved to free cells", moved ) : std::string() ) +
			( refund ? std::format( " {} C-bills refunded.", refund ) : std::string() );
	loadNotice = mc2::inventory_restore::rulesSwitchNotice( std::move( loadNotice ), removed || moved, restored );
	MC2_LOG( Io, Info, "rules switch: {}", loadNotice );
}

void LogisticsData::reloadForModLayers()
{
	mc2::prewarm::service().cancelMain( m_phaseBJob );
	m_phaseBJob.reset();
	resetCampaignRoster();
	modifiedVariant.reset();
	oldVariant = nullptr;
	++s_catalogGeneration;   // every list that kept a pointer into the catalog has to fill itself again
	variants.clear();
	vehicles.clear();
	buildings.clear();
	components.clear();
	vehiclePilot.reset();
	vehiclePilotTried = false;
	missionInfo.reset();
	campaignSoldKey.clear(); campaignSoldStems.clear();	// the new layers sell what their own purchase files say
	campaignChosen = false;   // initFast below loads campaign.fit: nobody picked that
	m_phaseAComplete = m_phaseBComplete = false;
	initFast();
	MC2_LOG(Io, Info, "logistics: catalog reloaded for the mounted mod layers");
}

void LogisticsData::clearVariants()
{
	// Newest first: the player-made variants are deleted from the back of the list forward.
	for ( auto iter = variants.end(); iter != variants.begin(); )
	{
		--iter;
		if ( !(*iter)->isDesignerMech() )
		{
			iter = variants.erase( iter );
		}
	}
}

std::optional<std::reference_wrapper<LogisticsMech>> LogisticsData::getMech( mc2::czstring MechName, mc2::czstring pilotName )
{
	const std::string wanted = mc2::str::from_c( MechName );
	for ( auto iter = inventory.begin(); iter != inventory.end(); ++iter )
	{
		if ( mc2::str::iequals( (*iter)->getName(), wanted ) )
		{
			if ( !pilotName )
			{
				if ( !(*iter)->getPilot() )
					return **iter;
			}

			else
			{
				if ( (*iter)->getPilot() && mc2::str::iequals( (*iter)->getPilot()->getName(), mc2::str::from_c( pilotName ) ) )
					return **iter;
			}
		}
	}

	return std::nullopt;
}

void LogisticsData::removeMechFromInventory( mc2::czstring mechName, mc2::czstring pilotName )
{
	auto pMech = getMech( mechName, pilotName );

	gosASSERT( pMech );

	if ( pMech )
	{
		if ( currentlyModifiedMech == &pMech->get() )
			cancelMechModfications();
		std::erase_if( inventory, [pMech](const auto& mech) { return mech.get() == &pMech->get(); } );
	}
}

LogisticsPilot* LogisticsData::getPilotByFileName( std::string_view fileName )
{
	for ( auto& pilot : pilots )
		if ( mc2::str::iequals( pilot.getFileName(), fileName ) )
			return &pilot;
	return nullptr;
}

std::optional<std::reference_wrapper<LogisticsPilot>> LogisticsData::getPilot( mc2::czstring pilotName )
{
	const std::string wanted = mc2::str::from_c( pilotName );
	// look for available ones first
	for ( auto iter = pilots.begin(); iter != pilots.end(); ++iter )
	{
		if ( (*iter).isAvailable() )
		{
			if ( mc2::str::iequals( (*iter).getName(), wanted ) )
			{
				return *iter;
			}
		}
	}

	for ( auto iter = pilots.begin(); iter != pilots.end(); ++iter )
	{
		if ( mc2::str::iequals( (*iter).getName(), wanted ) )
		{
			return *iter;
		}
	}

	return std::nullopt;
}

std::optional<std::reference_wrapper<LogisticsVariant>> LogisticsData::getVariant( mc2::czstring mechName )
{
	const std::string wanted = mc2::str::from_c( mechName );
	for ( auto iter = variants.begin(); iter != variants.end(); ++iter )
	{
		if ( mc2::str::iequals( (*iter)->getName(), wanted ) )
			return **iter;
	}

	return std::nullopt;
}

LogisticsVariant* LogisticsData::variantOfFile( std::string_view stem, int number )
{
	LogisticsVariant* first = nullptr;
	int seen = 0;
	for ( auto& variant : variants )
	{
		if ( !variant->isDesignerMech() || !mc2::str::iequals( mc2::str::file_stem( variant->getFileName() ), stem ) ) continue;
		if ( seen++ == number ) return variant.get();
		if ( !first ) first = variant.get();
	}
	return first;
}

LogisticsVariant* LogisticsData::variantByFitID( long fitID, bool vehicle )
{
	for (auto& variant : variants)
		if (variant->getChassis()->isVehicle() == vehicle && variant->getChassis()->fitID == fitID)
			return variant.get();
	return nullptr;
}
