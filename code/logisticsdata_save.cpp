#include "../mclib/campaign_mod_catalogue.h"
#include "campaign_extra_game.h"
// LogisticsData: removeMechsInForceGroup, pilot ranking, save / load, setMissionCompleted and the mech / pilot / variant lookups.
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


namespace {

// Everything a save keeps of the roster, read from the loaded state: hidden inventory and every pilot's stored fields. The parts are the
// installed component ids (what the mechs carry), not the shop's availability catalog.
template <class Data, class Inventory, class Pilots>
void printCampaignState( std::string_view when, Data& data, const Inventory& inventory, Pilots& pilots )
{
	mc2::campaignstate::State state;
	state.campaign = data.getCampaignName();
	state.mission = data.getCurrentMission();
	state.missionNum = data.getCurrentMissionNum();
	state.cbills = data.getCBills();
	state.resourcePoints = data.getResourcePoints();
	std::map<long, int> installed;
	for ( const auto& mech : inventory )
	{
		const auto& d = mech->damage;
		const int full = d.armorFull + d.structureFull;
		const int lost = d.armorLost() + d.structureLost();
		const int pct = !d.any() ? 0 : full > 0 ? std::min( 100, lost * 100 / full ) : 100;
		const std::string damage = mc2::campaignstate::damageText( { d.armor.begin(), d.armor.end() }, { d.structure.begin(), d.structure.end() },
			d.engine, d.wreck, d.armorFull, d.structureFull );
		const LogisticsPilot* holder = mech->getPilot();
		std::string loadout;
		long ids[128];
		long count = 0;
		if ( mech->getComponentCount() <= static_cast<long>( std::size( ids ) ) )
		{
			mech->getComponents( count, ids );
			std::ranges::sort( ids, ids + count );
			for ( long i = 0; i < count; ++i ) { ++installed[ids[i]]; loadout += std::format( "{},", ids[i] ); }
		}
		state.units.push_back( { mech->getFileName(), mech->getName(), pct, holder ? holder->getFileName() : mech->getKeptPilotKey(), damage, loadout,
			mech->getForceGroup() } );
	}
	for ( const auto& [id, n] : installed ) state.parts.emplace_back( std::to_string( id ), n );
	// Only what the save file holds and the load restores: the rank is derived from the skills at load, and "used" and "just died" are
	// mission-scoped flags the file does not carry.
	for ( auto& pilot : pilots )
	{
		std::string row = std::format( "{}:{:.6f}:{:.6f}:{}:{}:{}:{}:{}:{}:", pilot.getFileName(), pilot.getGunnery(), pilot.getPiloting(), pilot.getMechKills(),
			pilot.getVehicleKills(), pilot.getInfantryKills(), pilot.getNumberMissions(), mc2::campaignstate::storedWounds( pilot.isDead(), pilot.wounds ), pilot.isDead() ? 1 : 0 );
		for ( int i = 0; i < MAX_MISSIONS; ++i ) row += pilot.getMissionPlayed( i ) ? '1' : '0';
		row += ':';
		for ( int i = 0; i < MAX_MEDAL; ++i ) row += pilot.getMedalArray()[i] ? '1' : '0';
		row += ':';
		for ( int i = 0; i < NUM_SPECIALTY_SKILLS; ++i ) row += pilot.getSpecialtySkills()[i] ? '1' : '0';
		state.pilots.push_back( std::move( row ) );
	}
	MC2_LOG( Io, Info, "{}", mc2::campaignstate::line( when, state ) );
}

}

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

static std::expected<std::vector<std::string>, long> savedChassisNames(FitIniFile& file)
{
	std::vector<std::string> named;
	long count = 0;
	file.seekBlock("General");
	file.readIdLong("InventoryCount", count);
	count = mc2::logistics_save::clampSavedCount(count).value;   // same bound as the inventory load below (logged there)
	for (long i = 0; i < count; ++i)
		if (file.seekBlock(std::format("Inventory{}", i).c_str()) == NO_ERR)
			if (const auto chassis = objective_text::readPlain(file, "Chassis"))
				named.push_back(*chassis);
	count = 0;
	file.seekBlock("General");
	file.readIdLong("VariantCount", count);
	if (!mc2::logistics_save::variantCountValid(count))
	{
		MC2_LOG(Io, Error, "logistics: save VariantCount = {} is outside 0..{}; refusing the file", count, mc2::logistics_save::kMaxSavedVariants);
		return std::unexpected(INVALID_FILE_NAME);
	}
	for (long i = 0; i < count; ++i)
	{
		if (file.seekBlock(std::format("Variant{}", i).c_str()) != NO_ERR)
		{
			MC2_LOG(Io, Error, "logistics: save names {} variants but [Variant{}] is missing; refusing the file", count, i);
			return std::unexpected(INVALID_FILE_NAME);
		}
		auto chassis = objective_text::readPlain(file, "Chassis");
		if (!chassis) chassis = objective_text::readPlain(file, "LayoutChassis");
		if (chassis) named.push_back(*chassis);
	}
	return mc2::inventory_restore::savedChassisStems(named);
}

void saveCampaignGlobalVars(int (&out)[16]);   // ablmc2_roster.cpp (mission.h)
void restoreCampaignGlobalVars(const int (&in)[16]);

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

// Purchase All as the save has it. The catalog is built before the save's rules are published (a refused save must not change them), so the build
// gets this answer by itself.
static bool savedPurchaseAll(FitIniFile& file)
{
	return mc2::mods::selected(mc2::rules::readFit(file, mc2::rules::legacyCampaignMods).mods, "@purchase-all");
}

std::expected<void, long> LogisticsData::validateCampaignSave(FitIniFile& file)
{
	missingPackName().clear();   // a refusal never names the pack of an earlier attempt
	long result = file.seekBlock( "Version" );
	if (result != NO_ERR)
	{
		PAUSE(("SaveGame has no version number.  Not Loading"));
		return std::unexpected(-1L);
	}

	long testVersionNum = 0;
	result = file.readIdLong( "VersionNumber", testVersionNum);
	if (result != NO_ERR)
	{
		PAUSE(("SaveGame has no version number.  Not Loading"));
		return std::unexpected(-1L);
	}

	if (!mc2::logistics_save::saveVersionReadable(testVersionNum))
	{
		PAUSE(("SaveGame is not Version %d.  It was Version %d which is not valid!",SaveGameVersionNumber,testVersionNum));
		return std::unexpected(-1L);
	}

	if ( !mc2::logistics_save::completeSave( file ) )
		return std::unexpected(INVALID_FILE_NAME);

	// An oversized roster count is refused here, before any caller (direct load, cross-mod preflight) mutates live state.
	file.seekBlock( "General" );
	const char* offender = nullptr;
	if ( !mc2::logistics_save::savedCountsValid( file, &offender ) )
	{
		MC2_LOG(Io, Error, "logistics: save {} is outside 0..{}; refusing the file", offender, mc2::logistics_save::kMaxSavedCount);
		return std::unexpected(INVALID_FILE_NAME);
	}

	// An owned mech whose pack is gone would be dropped by the restore and the next save would keep the smaller roster: refuse before anything changes.
	{
		auto missing = mc2::logistics_save::missingSavedPack( file, []( FitIniFile& block ) { return objective_text::readPlain( block, "PurchasePack" ); } );
		if ( !missing.empty() )
		{
			MC2_LOG(Io, Error, "logistics: the save owns mechs of pack '{}', which is not installed; refusing the load, the save is unchanged", missing);
			missingPackName() = std::move( missing );
			return std::unexpected(CAMPAIGN_SAVE_PACK_MISSING);
		}
	}

	LogisticsMissionInfo probe;
	if (auto checked = probe.load(file); !checked)
		return checked;
	// A completed company is an archive. Refuse continuation before changing
	// live state. An appended group leaves savedCampaignFinished() false.
	if (probe.savedCampaignFinished() && (probe.linear().archiveWhenFinished || PlayerFrontEnd::activeModId() == "mw4_campaign"))
	{
		mc2::career::State saved;
		if (mc2::career::read(file, saved) == mc2::career::Read::bad || !saved.active())
			return std::unexpected(CAMPAIGN_SAVE_FINISHED);
	}
	return {};
}

std::expected<void, long> LogisticsData::load( FitIniFile& file )
{
	// The optional career block never decides whether the campaign loads: an unreadable one is logged, kept raw for the next save, and the
	// career stays inactive.
	mc2::career::State restoredCareer;
	std::string restoredCareerRaw;
	bool restoredCareerRawLost = false;
	if (mc2::career::read(file, restoredCareer) == mc2::career::Read::bad)
	{
		restoredCareer = {};
		if (auto kept = mc2::career::captureRaw(file))
		{
			restoredCareerRaw = std::move(*kept);
			MC2_LOG(Io, Warn, "career: the save's [Career] block is unreadable or from a newer build; loading the campaign without it (kept {} raw bytes)", std::ssize(restoredCareerRaw));
		}
		else
		{
			restoredCareerRawLost = true;
			MC2_LOG(Io, Error, "career: the save's [Career] block is unreadable and too large to keep; the campaign loads, saving over this file is refused");
		}
	}
	if (auto validated = validateCampaignSave(file); !validated)
		return validated;

	// A save keeps the chassis it owns (a compat-kit mech bought under Purchase All) whatever the rules say now: the catalog must offer every
	// chassis the file names, so one the catalog lacks makes it rebuild with those stems added (loadVariants).
	auto wanted = savedChassisNames(file);
	if (!wanted)
		return std::unexpected(wanted.error());
	auto previousWanted = std::exchange(savedChassisWanted, std::move(*wanted));
	// A catalog built from here on takes Purchase All from the save. The answer ends with this load, refused or not: after it the published rules hold.
	savePurchaseAll = savedPurchaseAll(file);
	struct EndAnswer { std::optional<bool>& answer; ~EndAnswer() { answer.reset(); } } endAnswer{savePurchaseAll};
	{
		ensureMechBayDataLoaded("save-load");   // finishes a catalog build already under way, so the check below sees the whole catalog
		{
			const bool missing = std::ranges::any_of(savedChassisWanted, [&](std::string_view stem) {
				return std::ranges::none_of(variants, [&](const auto& v) { return mc2purchase::sameStem(std::filesystem::path(v->getFileName()).stem().string(), stem); });
			});
			const bool otherShop = mc2::inventory_restore::catalogNeedsRebuild(catalogBuild, *savePurchaseAll);
			if (missing || otherShop)
			{
				MC2_LOG(Core, Info, "logistics: {}; rebuilding the catalog", missing ? "the save names a chassis the catalog lacks" : "the save has another Purchase All than the catalog");
				if (auto checked = preflightModCampaignSave(file); !checked) {
					savedChassisWanted = std::move(previousWanted);
					return checked;
				}
				reloadForModLayers();
			}
		}
	}
	ensureMechBayDataLoaded("save-load");
	VARIANT_LIST savedVariants;
	std::vector<LayoutNote> savedNotes;
	if (auto staged = readSavedVariants(file, savedVariants, savedNotes); !staged)
	{
		savedChassisWanted = std::move(previousWanted);
		return staged;
	}
	// An owned mech the catalog cannot give back would be dropped, and the next save would keep the smaller roster: refuse before anything changes.
	if (auto lost = firstUnrestorableMech(file, savedVariants); !lost.empty())
	{
		MC2_LOG(Io, Error, "logistics: the save owns a mech that cannot be restored ({}); refusing the load, the save is unchanged", lost);
		missingPackName() = std::move(lost);
		savedChassisWanted = std::move(previousWanted);
		return std::unexpected(CAMPAIGN_SAVE_PACK_MISSING);
	}

	if (!missionInfo)
		missionInfo = std::make_unique_for_overwrite<LogisticsMissionInfo>();
	campaignSoldKey.clear(); campaignSoldStems.clear();   // the campaign the file names sells its own chassis
	const auto homeSlot = mc2::career::homeSlot(restoredCareer);
	if (const auto restored = missionInfo->load(file, homeSlot); !restored)
	{
		savedChassisWanted = std::move(previousWanted);
		return std::unexpected(restored.error());
	}
	campaignChosen = true;
	careerTrip.reset();   // another game was loaded, or the company itself: returnHome holds a copy
	// The contract's map is gone: the company loads all the same, and a contract that was about to be played waits at the hub, where LAUNCH says why.
	if (!homeSlot.mission.empty() && !missionInfo->contractIs(homeSlot.mission))
		restoredCareer.recall();

	mc2::rules::publish(mc2::rules::readFit(file, mc2::rules::legacyCampaignMods));
	resetCampaignRoster();
	restoreReport = {};
	loadNotice.clear();
	resourcePoints = 0;
	for (auto& variant : savedVariants)
		variants.push_back(std::move(variant));
	layoutNotes = std::move(savedNotes);

	file.seekBlock("General");
	mc2::campaignPlaythrough = objective_text::readPlain( file, "Playthrough" ).value_or( std::string() );   // "" for a save from before the key; its next after-mission save starts one
	long pilotCount = 0, inventoryCount = 0;
	file.readIdLong( "PilotCount", pilotCount );
	file.readIdLong( "InventoryCount", inventoryCount );
	for ( auto [key, count] : { std::pair<const char*, long*>{ "PilotCount", &pilotCount }, std::pair<const char*, long*>{ "InventoryCount", &inventoryCount } } )
	{
		const auto clamped = mc2::logistics_save::clampSavedCount( *count );
		if ( clamped.outOfRange )
			MC2_LOG(Core, Error, "logistics: save {} = {} is outside 0..{}; loading {}", key, *count, mc2::logistics_save::kMaxSavedCount, clamped.value);
		*count = clamped.value;
	}
	file.readIdBoolean( "FirstTimeResults", MissionResults::FirstTimeResults);
	pendingSalaries = pendingMaintenance = 0;
	file.readIdLong( "PendingSalaries", pendingSalaries );
	file.readIdLong( "PendingMaintenance", pendingMaintenance );
	scriptMoney.load( file );
	rpLedger.load( file );
	hiredPilots.clear();
	{
		long hiredCount = 0;
		file.readIdLong( "HiredPilotCount", hiredCount );
		for ( long i = 0; i < std::clamp( hiredCount, 0L, 4096L ); ++i )
		{
			char hiredName[256] = {};
			if ( NO_ERR == file.readIdString( std::format( "HiredPilot{}", i ).c_str(), hiredName, 255 ) && hiredName[0] )
				hiredPilots.insert( hiredName );
		}
	}

	char tmp[64];

	// load pilots
	for (int i = 0; i < pilotCount; i++ )
	{
		mc2::fmt::to_buf(tmp, "Pilot{:d}", mc2::fmt::as_i32(i));
		if ( NO_ERR != file.seekBlock( tmp ) )
		{
			restoreReport.pilots.push_back( "Pilot " + std::to_string( i ) );
			MC2_LOG(Core, Error, "logistics: saved pilot block {} is missing", tmp);
			continue;
		}

		// A pilot block without a FileName matches no pilot.
		const std::string pilotKey = objective_text::readPlain( file, "FileName" ).value_or( std::string() );

		// pilot should already exist
		bool matched = false;
		for ( auto pIter = pilots.begin(); pIter != pilots.end(); ++pIter )
		{
			if ( mc2::str::iequals( (*pIter).getFileName(), pilotKey ) )
			{
				(*pIter).load( file );
				matched = true;
			}

			(*pIter).setAvailable( true );
		}
		if ( !matched )
		{
			restoreReport.pilots.push_back( pilotKey.empty() ? "Pilot " + std::to_string( i ) : pilotKey );
			MC2_LOG(Core, Error, "logistics: saved pilot {} matches no roster pilot", tmp);
		}
	}

	readExtra( file );   // resolve saved profiles before matching the inventory
	// load inventory: a mech that cannot come back as saved is reported, never dropped silently
	int count = 0;
	std::vector<LogisticsMech*> byEntry( static_cast<std::size_t>( inventoryCount ) );
	for (int i = 0; i < inventoryCount; i++ )
	{
		mc2::fmt::to_buf(tmp, "Inventory{:d}", mc2::fmt::as_i32(i)) ;
		if ( NO_ERR != file.seekBlock( tmp ) )
		{
			restoreReport.dropped.push_back( tmp );
			MC2_LOG(Core, Error, "logistics: saved inventory block {} is missing; that mech cannot be restored", tmp);
			continue;
		}

		const auto had = inventory.size();
		(void)loadMech( file, count, i );   // the outcome is recorded in restoreReport
		if ( inventory.size() > had ) byEntry[i] = inventory.back().get();
	}
	applyExtra( byEntry );
	restoreReport.inventoryEntries = inventoryCount;
	restoreReport.loaded = static_cast<long>( std::ssize( inventory ) );
	MC2_LOG(Core, Info, "logistics: save inventory restored entries={} loaded={}", inventoryCount, restoreReport.loaded);
	if ( const auto hidden = std::ranges::count_if( inventory, [this]( const auto& mech ) { return footHidden( mech->getVariant() ); } ) )
		MC2_LOG(Core, Info, "logistics: {} foot infantry kept in the save, not shown or deployable", hidden);
	if ( mc2::inventory_restore::needsNotice( restoreReport ) )
	{
		loadNotice = mc2::inventory_restore::noticeText( restoreReport );
		if ( restoreReport.loaded == 0 )
			MC2_LOG(Core, Error, "logistics: save has {} inventory entries but none could be restored", inventoryCount);
		MC2_LOG(Core, Warn, "logistics: save restored with changes: entries={} loaded={} stock_fallback={} dropped={}",
			inventoryCount, restoreReport.loaded, std::ssize( restoreReport.replaced ), std::ssize( restoreReport.dropped ));
	}

	vehicleStock.held.clear();
	const bool stockpileBlockPresent = NO_ERR == file.seekBlock( "VehicleStockpile" );
	if ( stockpileBlockPresent )
	{
		long kinds = 0;
		file.readIdLong( "Kinds", kinds );
		for ( long k = 0; k < kinds && k < 256; ++k )
		{
			char key[32]; char name[128] = {};
			mc2::fmt::to_buf( key, "Name{:d}", mc2::fmt::as_i32(k) );
			if ( file.readIdString( key, name, sizeof(name) ) != NO_ERR ) continue;
			long n = 0;
			mc2::fmt::to_buf( key, "Count{:d}", mc2::fmt::as_i32(k) );
			file.readIdLong( key, n );
			vehicleStock.add( name, n );
		}
	}
	// A save from before the stockpile held its salvaged vehicles in the inventory: move them across, once (the re-save has the block).
	for ( auto iter = inventory.begin(); iter != inventory.end(); )
	{
		LogisticsVariant* variant = (*iter)->getVariant();
		// Hidden foot infantry (never deployed, so no force group) is no salvaged vehicle: its entry and its Pilot key stay as loaded.
		if ( variant && !footHidden( variant ) && mc2::rules::migrateVehicleToStockpile( stockpileBlockPresent, variant->getChassis()->isVehicle(),
		                                            (*iter)->getForceGroup() != 0, rules().purchaseVehicles ) )
		{
			stockVehicle( (*iter)->getVariant() );
			(*iter)->setPilot( nullptr );
			iter = inventory.erase( iter );
		}
		else
			++iter;
	}

	// A migrated variant that dropped components pays the full cost back, once per owned mech of that variant (equipment is
	// worth C-bills only; there is no component inventory). The re-saved file holds the solved cells, so this never repeats.
	for ( LayoutNote& n : layoutNotes )
	{
		long droppedCost = 0;
		for ( const LogisticsVariant::DroppedComponent& d : n.report.dropped )
			droppedCost += d.cost;
		for ( const auto& m : inventory )
			if ( m->getVariant() == n.variant )
				++n.mechs;
		n.refund = mc2::mechlab_loc::layoutRefund( droppedCost, n.mechs );
		if ( n.report.dropped.empty() )
			continue;
		const int before = missionInfo->getCBills();
		missionInfo->incrementCBills( static_cast<int>( n.refund ) );
		mc2::fmt::print_err( "[LOADOUT_MIGRATE] refund variant=\"{}\" mechs={} cbills={} balance={}->{}\n",
			n.name, n.mechs, n.refund, before, missionInfo->getCBills() );
	}

	updateAvailability();
	career = std::move(restoredCareer);
	careerRaw = std::move(restoredCareerRaw);
	careerRawLost = restoredCareerRawLost;
	// A v1 career saved after the last campaign mission has Group past the last group and no Completed list; load() clamped the group, so the
	// last mission would count as open. Both blocks are read by now: the finished campaign's last group is written into the won list (the v2 save
	// keeps it). A finished career re-saved by a build before this one has Group=25 and no history: nothing tells it from a company before its
	// last mission, so it gets that last contract once more. Accepted, not a finding.
	if ( career.active() && career.order == mc2::career::Order::campaign && missionInfo->savedCampaignFinished() )
		for ( auto& mission : missionInfo->lastGroupMissionNames() )
			if ( !mc2::career::hasWon( career, mission ) && std::ssize( career.completed ) < mc2::career::maxCompleted )
				career.completed.push_back( std::move( mission ) );


	// The campaign script variables (ablmc2_roster.cpp). Read into a zeroed copy and applied only here, after the load took: an
	// older save has no block and starts every slot at zero.
	{
		int vars[16];
		mc2::save::readCampaignVars( file, vars );
		restoreCampaignGlobalVars( vars );
	}

	printCampaignState( "loaded", *this, inventory, pilots );
	return {};
}

std::expected<void, long> LogisticsData::loadVariant(FitIniFile& file)
{
	return readSavedVariant(file, variants, layoutNotes);
}

// Rejects (rather than clamps) a VariantCount outside 0..kMaxSavedCount; a zero or missing key stays 0.
static bool variantCountInRange(long count)
{
	if (mc2::logistics_save::variantCountValid(count))
		return true;
	MC2_LOG(Io, Error, "logistics: save VariantCount = {} is outside 0..{}; refusing the file", count, mc2::logistics_save::kMaxSavedVariants);
	return false;
}

std::expected<void, long> LogisticsData::readSavedVariants(
	FitIniFile& file, VARIANT_LIST& destination, std::vector<LayoutNote>& notes)
{
	long count = 0;
	file.seekBlock("General");
	file.readIdLong("VariantCount", count);
	if (!variantCountInRange(count))
		return std::unexpected(INVALID_FILE_NAME);
	for (long i = 0; i < count; ++i)
	{
		const auto block = std::format("Variant{}", i);
		if (file.seekBlock(block.c_str()) != NO_ERR)
			return std::unexpected(INVALID_FILE_NAME);
		if (auto variant = readSavedVariant(file, destination, notes); !variant)
			return variant;
	}
	return {};
}

bool equipmentAddPublishes();   // logisticsdata_init.cpp

std::string LogisticsData::firstUnrestorableMech(FitIniFile& file, const VARIANT_LIST& savedVariants)
{
	namespace ir = mc2::inventory_restore;
	// loadMech looks in the catalog after resetCampaignRoster(), where clearVariants() has removed every variant that is not a designer mech:
	// what survives is the designer entries of the live list plus the save's own variants.
	std::vector<const VARIANT_LIST::value_type::element_type*> restored;
	for (const auto& v : variants)
		if (v->isDesignerMech())
			restored.push_back(v.get());
	for (const auto& v : savedVariants)
		restored.push_back(v.get());
	std::vector<ir::Candidate> candidates;
	for (const auto* v : restored)
		candidates.push_back({ mc2purchase::chassisSource(v->getFileName()), v->getFileName(), v->getName(), v->isDesignerMech() });
	long entries = 0;
	file.seekBlock("General");
	file.readIdLong("InventoryCount", entries);
	entries = mc2::logistics_save::clampSavedCount(entries).value;
	for (long i = 0; i < entries; ++i)
	{
		if (file.seekBlock(std::format("Inventory{}", i).c_str()) != NO_ERR)
			continue;
		ir::Saved saved;
		saved.variant = objective_text::readPlain(file, "Variant").value_or(std::string());
		saved.chassis = objective_text::readPlain(file, "Chassis").value_or(std::string());
		saved.pack = objective_text::readPlain(file, "PurchasePack");
		bool designerFlag = false;
		if (file.readIdBoolean("Designer", designerFlag) == NO_ERR)
			saved.designer = designerFlag;
		if (ir::decide(saved, candidates).kind != ir::Match::Dropped)
			continue;
		// A save-extra campaign names a mech by its profile key, which loadMech turns into the variant name, but only for a variant of the
		// saved chassis: a key that matches another chassis restores nothing.
		if (!saved.variant.empty() && saved.designer.value_or(true) && std::ranges::any_of(restored, [&](const auto* v) { return v->matchesKey(saved.variant) && ir::sameChassis(v->getFileName(), saved.chassis); }))
			continue;
		if (saved.pack && !saved.pack->empty() && !ir::compatPack(*saved.pack))
			return saved.pack->substr(0, saved.pack->find('#'));
		return "'Mech " + saved.variant + " (" + (saved.chassis.empty() ? std::string("unknown chassis") : ir::chassisStem(saved.chassis)) + ")";
	}
	return {};
}

std::expected<void, long> LogisticsData::probeSavedVariants(FitIniFile& file)
{
	if (!instance)
		return {};
	LogisticsData& live = *instance;
	const auto wanted = savedChassisNames(file);
	if (!wanted)
		return std::unexpected(wanted.error());   // load() refuses it after teardown
	const bool missing = std::ranges::any_of(*wanted, [&](std::string_view stem) {
		return std::ranges::none_of(live.variants, [&](const auto& v) { return mc2purchase::sameStem(std::filesystem::path(v->getFileName()).stem().string(), stem); });
	});
	if (missing || mc2::inventory_restore::catalogNeedsRebuild(live.catalogBuild, savedPurchaseAll(file)))
		return preflightModCampaignSave(file);   // load() rebuilds the catalogue first; the same throwaway-catalogue check, before teardown
	VARIANT_LIST scratchVariants;
	std::vector<LayoutNote> scratchNotes;
	if (auto read = live.readSavedVariants(file, scratchVariants, scratchNotes); !read)
		return read;
	if (auto lost = live.firstUnrestorableMech(file, scratchVariants); !lost.empty())
	{
		missingPackName() = std::move(lost);   // load() refuses the same save after teardown: say so before it
		return std::unexpected(CAMPAIGN_SAVE_PACK_MISSING);
	}
	return {};
}

std::expected<void, long> LogisticsData::preflightModCampaignSave(FitIniFile& file)
{
	if (auto validated = validateCampaignSave(file); !validated)
		return validated;
	auto wanted = savedChassisNames(file);
	if (!wanted)
		return std::unexpected(wanted.error());
	// Even a save with no custom variants is probed: an owned mech the prospective catalog lacks must refuse the load before the live campaign
	// is rebuilt (reloadForModLayers clears it).

	// Catalog construction can publish these globals under the save's mounted layers. The weapon table and the equipment ADD
	// pass only run into an empty table, so a table a previously played package left would hide the target package's ADD
	// weapons from this probe: it is set aside, the probe builds its own from the target layers, and the running one is put
	// back whatever the outcome. A refused probe also frees a table it loaded and puts back the equipment ADD rows (which
	// updateAvailability appends to the running catalog) and the package chassis list.
	struct RestoreProbeGlobals {
		PackageChassisRegistrySnapshot packages = packageChassisSnapshotRegistry();
		EquipmentAddFillSnapshot equipment = equipmentSnapshotAddFill();
		bool masterWasEmpty = !MasterComponent::masterList;
		bool isolate = !masterWasEmpty && equipmentAddPublishes();   // without the ADD pass the running table is what the load right after validates with
		decltype(MasterComponent::masterList) master = isolate ? std::exchange(MasterComponent::masterList, nullptr) : nullptr;
		long size = isolate ? std::exchange(MasterComponent::numComponents, 0L) : 0L;
		long arm = MasterComponent::armActuatorID, leg = MasterComponent::legActuatorID;
		long clan = MasterComponent::clanAntiMissileSystemID, sphere = MasterComponent::innerSphereAntiMissileSystemID;
		bool accepted = false;
		~RestoreProbeGlobals() {
			if (!accepted || isolate) {
				if (isolate || masterWasEmpty) {
					MasterComponent::freeMasterList();   // the probe's own table
					MasterComponent::masterList = master;
					MasterComponent::numComponents = size;
					MasterComponent::armActuatorID = arm;
					MasterComponent::legActuatorID = leg;
					MasterComponent::clanAntiMissileSystemID = clan;
					MasterComponent::innerSphereAntiMissileSystemID = sphere;
				}
				equipmentRestoreAddFill(std::move(equipment));
			}
			if (!accepted) packageChassisRestoreRegistry(std::move(packages));
		}
	} globals;
	if (globals.isolate) equipmentRestoreAddFill({});   // the running package's rows must not stand in for the target's
	auto* previous = std::exchange(instance, nullptr);
	struct RestoreInstance {
		LogisticsData* previous;
		~RestoreInstance() { LogisticsData::instance = previous; }
	};
	LogisticsData probe;
	RestoreInstance restore{previous};
	probe.initComponents();
	probe.savedChassisWanted = std::move(*wanted);
	probe.savePurchaseAll = savedPurchaseAll(file);
	probe.initVariants();
	VARIANT_LIST savedVariants;
	std::vector<LayoutNote> savedNotes;
	auto result = probe.readSavedVariants(file, savedVariants, savedNotes);
	if (result)
		if (auto lost = probe.firstUnrestorableMech(file, savedVariants); !lost.empty())
		{
			MC2_LOG(Io, Error, "logistics: the save owns a mech that cannot be restored ({}); refusing the load before the catalog is rebuilt", lost);
			missingPackName() = std::move(lost);
			result = std::unexpected(CAMPAIGN_SAVE_PACK_MISSING);
		}
	globals.accepted = result.has_value();
	return result;
}

std::expected<void, long> LogisticsData::readSavedVariant(
	FitIniFile& file, VARIANT_LIST& destination, std::vector<LayoutNote>& notes)
{
	char tmp[256] = {};

	std::optional<std::string> chassisKey = objective_text::readPlain( file, "Chassis" );
	if ( !chassisKey )   // a layout-revised variant names its chassis under LayoutChassis (code/logistics_save_version.h)
		chassisKey = objective_text::readPlain( file, "LayoutChassis" );
	if ( !chassisKey )
	{
		MC2_LOG(Core, Warn, "logistics: a saved variant has no Chassis and is rejected");
		return std::unexpected(INVALID_FILE_NAME);
	}

	const LogisticsChassis* pChassis  = nullptr;
	const auto chassisPack = objective_text::readPlain(file, "PurchasePack");
	// go out and find that chassis
	for ( auto vIter = variants.begin(); vIter != variants.end(); ++vIter )
	{
		if ( (*vIter)->isDesignerMech() && mc2purchase::identityMatches(mc2purchase::chassisSource((*vIter)->getFileName()),
			(*vIter)->getFileName(), chassisPack, *chassisKey) )
		{
			pChassis = (*vIter)->getChassis();
		}
	}

	if ( !pChassis ) // we can always try and make it ourseleves, but it should have been loaded by now
	{
		return std::unexpected(INVALID_FILE_NAME);
	}

	// A variant without a name would take the chassis file name, so it is rejected.
	const std::optional<std::string> variantName = objective_text::readPlain( file, "VariantName" );
	if ( !variantName )
	{
		MC2_LOG(Core, Warn, "logistics: a saved variant of chassis '{}' has no VariantName and is rejected", *chassisKey);
		return std::unexpected(INVALID_FILE_NAME);
	}

	long savedRev = 0;
	const long revRead = file.readIdLong("LayoutRev", savedRev);
	savedRev = mc2::mechlab_loc::savedLayoutRev(revRead, savedRev);
	const auto* package = pChassis->getPackage();
	const auto layoutAction = mc2::mechlab_loc::savedLayoutAction(savedRev, package ? package->layoutRev : 1);
	if (layoutAction == mc2::mechlab_loc::SavedLayoutAction::PackDefault) {
		MC2_LOG(Core, Warn, "logistics: skipping saved variant '{}' layout rev {} newer than installed {}; using pack default", *variantName, savedRev, package ? package->layoutRev : 1);
		return {};
	}

	// create the variant, add to the list
	auto variant = std::make_unique<LogisticsVariant>( pChassis, 0 );
	LogisticsVariant* pVariant = variant.get();
	pVariant->setName( *variantName );

	auto record = mc2pkg::readLocationVariant(file);
	if (!record) {
		return std::unexpected(INVALID_FILE_NAME);
	}
	LogisticsVariant::LoadoutReport report;
	// A rules switch in a running campaign (owner 12-11: "if it would push it out, just remove it"): a part the new rules no longer have is
	// removed from the variant and a part that no longer fits is moved or removed (setLoadout), never a rejected save. Every loaded save
	// outside the switch keeps the strict check: an unknown part is a missing mod.
	const bool repair = mc2::rules_switch::tolerantLoad();
	bool lostSensor = false;
	if (repair) {
		std::erase_if(record->items, [&](const auto& item) {
			if (getComponent(item.id)) return false;
			lostSensor |= item.x == -3 && item.location == 0 && item.slot == 2;   // the sensor's own place; an ECM or probe is at slot 3 and up
			report.dropped.push_back({std::format("part #{}", item.id), item.id, 0, "no-longer-exists"});
			return true;
		});
	} else {
		for (const auto& item : record->items) {
			if (!getComponent(item.id)) {
				return std::unexpected(INVALID_FILE_NAME);
			}
		}
	}
	if ((package && layoutAction == mc2::mechlab_loc::SavedLayoutAction::Migrate) || repair) {
		std::vector<LogisticsVariant::SavedComponent> saved;
		for (const auto& item : record->items) {
			LogisticsVariant::SavedComponent part{item.id, item.x, item.y};
			// Old pack layouts must derive places from the installed regions, not pin stale keys.
			if (layoutAction == mc2::mechlab_loc::SavedLayoutAction::Restore) {
				part.location = item.location; part.slot = item.slot; part.hardpoint = item.hardpoint;
			}
			saved.push_back(part);
		}
		// Pack-only sensors (e.g. 16) disappear on a rules switch: such a sensor is replaced with the same fallback as
		// materializeElectronics. A sensor or ECM that the player took out stays out.
		if (lostSensor &&record->electronicsExplicit && !pChassis->isVehicle() &&
			std::none_of(record->items.begin(), record->items.end(), [&](const auto& item) {
				return getComponent(item.id)->get().getType() == COMPONENT_FORM_SENSOR;
			})) {
			const int sensor = pChassis->getSensorID().value_or(13);
			if (auto component = getComponent(sensor); component && component->get().getType() == COMPONENT_FORM_SENSOR) {
				const bool restore = layoutAction == mc2::mechlab_loc::SavedLayoutAction::Restore;   // else the regions give the sensor its place
				saved.push_back({sensor, -3, -3 - sensor, restore ? 0 : -1, restore ? 2 : -1, 0});
			}
		}
		auto dropped = std::move(report.dropped);   // the parts that no longer exist, found above
		pVariant->setLoadout(saved, &report);
		report.dropped.insert(report.dropped.begin(), dropped.begin(), dropped.end());
		auto migrated = pVariant->locationRecord();
		migrated.armor = record->armor;
		migrated.armorExplicit = record->armorExplicit;
		migrated.edited = record->edited;
		migrated.electronicsExplicit = record->electronicsExplicit;
		if (!pVariant->restoreLocationRecord(std::move(migrated))) {
			return std::unexpected(INVALID_FILE_NAME);
		}
	} else if (!pVariant->restoreLocationRecord(std::move(*record))) {
		return std::unexpected(INVALID_FILE_NAME);
	}
	if ( report.moved > 0 || !report.dropped.empty() )
	{
		LayoutNote note;
		note.variant = pVariant;
		note.name = *variantName;
		note.chassis = pChassis->getPackage() ? pChassis->getPackage()->chassisId : *chassisKey;
		note.layoutRev = pChassis->getPackage() ? pChassis->getPackage()->layoutRev : 1;
		note.report = std::move( report );
		mc2::fmt::print_err( "[LOADOUT_MIGRATE] variant=\"{}\" chassis={} layout_rev={} kept={} moved={} dropped={}\n",
			note.name, note.chassis, note.layoutRev, note.report.kept, note.report.moved, static_cast<int>( note.report.dropped.size() ) );
		for ( const LogisticsVariant::DroppedComponent& d : note.report.dropped )
			mc2::fmt::print_err( "[LOADOUT_MIGRATE] dropped variant=\"{}\" component=\"{}\" id={} cost={} reason={}\n", note.name, d.name, d.id, d.cost, d.reason );
		notes.push_back( std::move( note ) );
	}

	destination.push_back(std::move(variant));
	return {};
}

std::expected<void, long> LogisticsData::loadMech( FitIniFile& file, int& count, long entry )
{
	namespace ir = mc2::inventory_restore;
	ir::Saved saved;
	saved.variant = objective_text::readPlain( file, "Variant" ).value_or( std::string() );
	saved.chassis = objective_text::readPlain( file, "Chassis" ).value_or( std::string() );
	saved.pack = objective_text::readPlain( file, "PurchasePack" );
	bool designerFlag = false;
	if ( file.readIdBoolean( "Designer", designerFlag ) == NO_ERR )
		saved.designer = designerFlag;
	if ( missionInfo->linear().saveExtra && saved.designer.value_or( true ) )
	{
		const auto profile = extra.profiles.find( entry );
		const auto& key = profile == extra.profiles.end() ? saved.variant : profile->second;
		for ( const auto& v : variants )
			if ( v->saveKey() != v->getName() && v->matchesKey( key ) && ir::sameChassis( v->getFileName(), saved.chassis ) )
			{
				saved.variant = v->getName();
				break;
			}
	}
	std::vector<ir::Candidate> candidates;
	candidates.reserve( variants.size() );
	for ( const auto& v : variants )
		candidates.push_back( { mc2purchase::chassisSource( v->getFileName() ), v->getFileName(), v->getName(), v->isDesignerMech() } );
	const ir::Decision decision = ir::decide( saved, candidates );
	auto mIter = variants.end();
	const std::string label = saved.variant + " (" + ( saved.chassis.empty() ? std::string( "unknown chassis" ) : ir::chassisStem( saved.chassis ) ) + ")";
	if ( decision.kind != ir::Match::Dropped )
		mIter = std::next( variants.begin(), static_cast<std::ptrdiff_t>( decision.index ) );
	if ( decision.kind == ir::Match::StockFallback )
	{
		// The saved loadout no longer exists (a pack recipe dropped it, or its mod is not installed): the mech keeps its chassis on the stock loadout.
		LayoutNote note;
		note.name = saved.variant;
		note.replacedWith = (*mIter)->getName();
		mc2::fmt::print_err( "[LOADOUT_MIGRATE] variant-replaced saved=\"{}\" now=\"{}\"\n", note.name, note.replacedWith );
		MC2_LOG(Core, Warn, "logistics: saved variant '{}' not found; mech kept on the stock loadout '{}'", saved.variant, note.replacedWith);
		layoutNotes.push_back( std::move( note ) );
		restoreReport.replaced.push_back( label );
	}
	else if ( decision.kind == ir::Match::Dropped )
	{
		MC2_LOG(Core, Error, "logistics: saved mech '{}' matches no chassis in the catalog and cannot be restored", label);
		restoreReport.dropped.push_back( label );
	}
	if ( mIter != variants.end() )
	{
		auto mech = std::make_unique<LogisticsMech>( mIter->get(), count );
		LogisticsMech* pMech = mech.get();
		// A mech without a Pilot key has no pilot: the key is never read as the variant text.
		const std::optional<std::string> pilotKey = objective_text::readPlain( file, "Pilot" );
		inventory.push_back( std::move(mech) );

		// Foot infantry the campaign does not sell stays in the save but takes no pilot, slot or drop weight.
		if ( footHidden( pMech->getVariant() ) )
		{
			if ( pilotKey.has_value() )
				pMech->keepPilotKey( *pilotKey );
			return {};
		}
		if ( pilotKey )
		{
			if (isVehicleUnit(pMech))
			{
				pMech->setPilot(getVehiclePilot());
				if (++count > -1 && count < 13) pMech->setForceGroup(count);
			}
			else for ( auto pIter = pilots.begin(); pIter != pilots.end(); ++pIter )
			{
				if ( !(*pIter).isUsed() && mc2::str::iequals( (*pIter).getFileName(), *pilotKey ) )   // a pilot a unit already holds is not given twice
				{
					pMech->setPilot( &(*pIter ) );
					count++;
					if ( count > -1 && count < 13 )
						pMech->setForceGroup( count );
					break;
				}
			}
		}

		// it could have had no pilot
		return {};
	}

	return std::unexpected(-1L); // failed in finding the variant
}



bool LogisticsData::addScriptMoney( long amount )
{
	if ( MPlayer || mc2::net::active() || !missionInfo || !missionInfo->linear().saveExtra || !objective_script_bridge::missionIsScriptHeld() )
		return false;
	scriptMoney.add( amount );
	return true;
}

void	LogisticsData::setMissionCompleted( )
{
#ifndef VIEWER
	if ( !mc2::net::completionPays( missionInfo->campaignOver() ) )
		return;	// the last mission was paid and the campaign is over: a second call for it pays nothing
	const auto observation = objectiveObservation();
	const int beforeMission = observation ? getCBills() : 0;
	extra.lastBonus = dropBonus();	// before the next mission's limit counts
	const bool keepDamage = missionInfo->linear().damage, keepWounds = missionInfo->linear().wounds;
	missionInfo->setMissionComplete();
	if (observation) {
		observation->Emit("resolve", 0, std::format("{{\"scope\":\"cbills\",\"stage\":\"mission\",\"old\":{},\"new\":{}}}", beforeMission, getCBills()));
	}

	objectivePayment = 0;
	rpJustAdded = 0;
	if ( extra.lastBonus ) addCBills( static_cast<int>( extra.lastBonus ) );
	if ( const long found = scriptMoney.take(); found > 0 ) addCBills( static_cast<int>( found ) );

	for ( auto iter = pilots.begin(); iter != pilots.end(); ++iter )
		{
			(*iter).setUsed( 0 );
		}

	for ( CObjective* pObjective : Team::home->objectives )
	{
		if (pObjective->IsHiddenTrigger() && pObjective->Title() == "MW4 event" && missionInfo->linear().saveExtra &&
			PlayerFrontEnd::activeModId() == "mw4_campaign") {
			const auto& name = pObjective->Description();
			if (pObjective->Status(Team::home->objectives) == OS_SUCCESSFUL)
				extra.mw4Events.insert(name);
			else
				extra.mw4Events.erase(name);
		}
		if ( pObjective->Status(Team::home->objectives) == OS_SUCCESSFUL )
		{
			const int beforeObjective = observation ? getCBills() : 0;
			// A named MW4 grant has no battlefield mover. Each executed site is a
			// separate saved trigger, even when two sites award the same variant.
			if ( pObjective->IsHiddenTrigger() && pObjective->Title() == "MW4 grant" &&
				 PlayerFrontEnd::activeModId() == "mw4_campaign" && missionInfo->linear().saveExtra )
			{
				if ( auto grant = getVariant( pObjective->Description().c_str() ) )
					addMechToInventory( &grant->get(), 0, static_cast<LogisticsPilot*>(nullptr) );
			}
			const int payoutBase = pObjective->ResourcePoints();
			const long payoutPct = mc2::rules::current().cbillMultiplier;
			const int payoutCredited = mc2::rules::payoutScaled(payoutBase, payoutPct);
			if (mc2_diag::tagRequested("GAME_RULES")) MC2_LOG(Core, Info, "[GAME_RULES] payout base={} pct={} credited={}", payoutBase, payoutPct, payoutCredited);
			addCBills( payoutCredited );
			objectivePayment += payoutCredited;
			if (observation) {
				pObjective->ObserveCBills(beforeObjective, getCBills());
			}
		}
	}

	// Campaign economy (MCO / MC2X; empty profile = stock: no change): unspent RP become C-Bills, then salaries and maintenance are paid.
	if ( const auto profile = economyProfile(); profile.any() )
	{
		const int cbillsBefore = getCBills();
		const std::int64_t exchanged = rpLedger.commit();   // a win: the in-mission RP exchange lands in the balance now
		if ( exchanged > 0 ) addCBills( static_cast<int>( std::min<std::int64_t>( exchanged, INT_MAX ) ) );
		else if ( exchanged < 0 ) decrementCBills( static_cast<int>( std::min<std::int64_t>( -exchanged, INT_MAX ) ) );
		const auto s = mc2::economy::settleMission( profile, getCBills(), getResourcePoints(), pendingSalaries, pendingMaintenance );
		const int delta = static_cast<int>( std::clamp<std::int64_t>( s.balance, 0, INT_MAX ) ) - getCBills();
		if ( delta > 0 ) addCBills( delta ); else if ( delta < 0 ) decrementCBills( -delta );
		if ( mc2_diag::tagRequested( "CAMPAIGN_ECONOMY" ) ) MC2_LOG(Core, Info, "[CAMPAIGN_ECONOMY] mission end: C-Bills {} -> {}, RP {} -> {} C-Bills, salaries {}, maintenance {}, unpaid {}",
			cbillsBefore, getCBills(), s.rpConverted, s.rpCbills, s.salaries, s.maintenance, s.unpaid);
		setResourcePoints( 0 );
		pendingSalaries = pendingMaintenance = 0;
	}

	if (observation) {
		observation->settled = true;
		if (missionInfo->campaignOver()) { observation->Finish(); }
	}
	missionInfo->weaponSupply.bought.clear(); // a completed mission replenishes the purchase allowance
	// Salvage settles on the salvage screen: a ticked row only (SalvageMechScreen::updateSalvage); settlement stocks no wreck.
	// Recover surviving pilots and their vehicles for the next mission.
	Team* pTeam = Team::home;

	int ForceGroupCount = 1;

	if ( pTeam )
	{
		const int roster = pTeam->getRosterSize();
		for ( int left = roster; left > 0; left-- )
		{
			const int i = missionInfo->linear().saveExtra ? roster - left : left - 1;   // MC2 turns the lance round after each mission
			Mover* pMover = static_cast<Mover*>(pTeam->getMover( i ));
			if ( pMover->prizeWreck && pMover->getObjectType()->getObjectTypeClass() == BATTLEMECH_TYPE )
			{
				// MW4 prize: a whole, undamaged, pilotless mech of its variant, however wrecked; no keepDamage entry.
				const char* vname = (static_cast<BattleMech*>(pMover))->variantName;
				LogisticsVariant* pVar = getVariant( vname ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
				if ( pVar )
					addMechToInventory( pVar, 0, static_cast<LogisticsPilot*>(nullptr) );
				continue;
			}
			if (pMover->isOnGUI() && pMover->getObjectType()->getObjectTypeClass() == VEHICLE_TYPE &&
				pMover->getCommanderId() == Commander::home->getId() && pMover->getMoveType() != MOVETYPE_AIR)
				recoverDeployedVehicle(pMover->getTypeHandle(), !missionInfo->linear().vehiclesOnce && !pMover->isDestroyed() && !pMover->isDisabled(), ForceGroupCount);

			// Carry-over diagnostics distinguish filtering from inventory recovery failure.
			{
				static const bool s_logiFlowTrace = false;
				if ( s_logiFlowTrace && pMover && mc2_diag::tagEnabled("LOGISTICS") )
				{
					int  _lg_otc  = pMover->getObjectType() ? static_cast<int>(pMover->getObjectType()->getObjectTypeClass()) : -1;
					bool _lg_gui  = pMover->isOnGUI();
					int  _lg_mt   = static_cast<int>(pMover->getMoveType());
					bool _lg_cmd  = (pMover->getCommanderId() == Commander::home->getId());
					bool _lg_pass = _lg_gui && (_lg_otc == BATTLEMECH_TYPE) && _lg_cmd && (_lg_mt != MOVETYPE_AIR);
					char _lg_nm[64]; const char* _lg_src = pMover->getName() ? pMover->getName() : "";
					size_t _lg_k;
					for (_lg_k=0; _lg_k<sizeof(_lg_nm)-1 && _lg_src[_lg_k]; ++_lg_k)
						_lg_nm[_lg_k] = (_lg_src[_lg_k]=='\\' || _lg_src[_lg_k]=='"') ? '_' : _lg_src[_lg_k];
					_lg_nm[_lg_k] = '\0';
					char _lg_buf[320];
					mc2::fmt::to_buf(_lg_buf, "{{\"site\":\"cull\",\"name\":\"{}\",\"on_gui\":{:d},\"type_class\":{:d},\"move_type\":{:d},\"cmd_match\":{:d},\"is_air\":{:d},\"dead\":{:d},\"carry_over\":{:d}}}", mc2::fmt::safe(_lg_nm), mc2::fmt::as_i32(_lg_gui?1:0), mc2::fmt::as_i32(_lg_otc), mc2::fmt::as_i32(_lg_mt), mc2::fmt::as_i32(_lg_cmd?1:0), mc2::fmt::as_i32((_lg_mt==MOVETYPE_AIR)?1:0), mc2::fmt::as_i32((pMover->isDestroyed()||pMover->isDisabled())?1:0), mc2::fmt::as_i32(_lg_pass?1:0));
					mc2_diag::writeEvent("LOGISTICS", 1, 0, _lg_buf);
				}
			}

			if ( pMover->isOnGUI() &&
				 (pMover->getObjectType()->getObjectTypeClass() == BATTLEMECH_TYPE) && 
				 (pMover->getCommanderId() == Commander::home->getId()) &&
				 (pMover->getMoveType() != MOVETYPE_AIR))
			{
				LogisticsMech* pMech = getMech( pMover->getName(), pMover->getPilot()->getName() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);

				DWORD base, highlight1, highlight2;
				(static_cast<Mech3DAppearance*>(pMover->getAppearance()))->getPaintScheme( base, highlight1, highlight2 );
				LogisticsPilot* pPilot = getPilotByFileName( pMover->getPilot()->getPortraitKey() );
				if ( !pPilot ) // Older mission saves may only have the display name.
					pPilot = getPilot( pMover->getPilot()->getName() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);

				{
					static const bool s_lfResolve = false;
					if ( s_lfResolve && mc2_diag::tagEnabled("LOGISTICS") )
					{
						const char* _r_pn = (pMover->getPilot() && pMover->getPilot()->getName()) ? pMover->getPilot()->getName() : "";
						const char* _r_vn = (static_cast<BattleMech*>(pMover))->variantName ? (static_cast<BattleMech*>(pMover))->variantName : "";
						char _r_nm[64], _r_pnm[64], _r_vnm[64];
						const char* _r_srcs[3] = { pMover->getName() ? pMover->getName() : "", _r_pn, _r_vn };
						char* _r_dsts[3] = { _r_nm, _r_pnm, _r_vnm };
						for (int _r_s=0; _r_s<3; ++_r_s) { size_t _r_k; for(_r_k=0;_r_k<63 && _r_srcs[_r_s][_r_k];++_r_k) _r_dsts[_r_s][_r_k]=(_r_srcs[_r_s][_r_k]=='\\'||_r_srcs[_r_s][_r_k]=='"')?'_':_r_srcs[_r_s][_r_k]; _r_dsts[_r_s][_r_k]='\0'; }
						char _r_buf[400];
						mc2::fmt::to_buf(_r_buf, "{{\"site\":\"resolve\",\"name\":\"{}\",\"pilot\":\"{}\",\"variant\":\"{}\",\"mech_found\":{:d},\"pilot_found\":{:d},\"dead\":{:d}}}", mc2::fmt::safe(_r_nm), mc2::fmt::safe(_r_pnm), mc2::fmt::safe(_r_vnm), mc2::fmt::as_i32(pMech?1:0), mc2::fmt::as_i32(pPilot?1:0), mc2::fmt::as_i32((pMover->isDestroyed()||pMover->isDisabled())?1:0));
						mc2_diag::writeEvent("LOGISTICS", 1, 0, _r_buf);
					}
				}
				if ( pMech )
				{
					if ( pMover->isDestroyed() || pMover->isDisabled() )
					{
						removeMechFromInventory( pMech->getName().c_str(), pMover->getPilot()->getName() );
					}
					else
					{
						removeMechFromInventory( pMech->getName().c_str(), pMover->getPilot()->getName() );
						LogisticsVariant* pVar = getVariant( (static_cast<BattleMech*>(pMover))->variantName ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
						addMechToInventory( pVar, ForceGroupCount++, pPilot, base, highlight1, highlight2 );
						if ( keepDamage && pVar ) inventory.back()->damage = mc2::extra::damageOf( *static_cast<BattleMech*>( pMover ) );
						if ( pPilot && !footHidden( pVar ) )   // a hidden foot unit takes no pilot
							pPilot->setUsed( true );

					}
				}
				else // mech was recovered during the mission (or was a deployed mech removed by removeMechsInForceGroup)
				{
					if ( !pMover->isDestroyed() && !pMover->isDisabled() )
					{
						const char* vname = (static_cast<BattleMech*>(pMover))->variantName;
						// The deployed snapshot holds the exact variant the mech went out with (a runtime or modified variant
						// can share its name with another): the snapshot of the same name AND pilot first, so a destroyed mech's
						// snapshot or a captured mech of the same name is never taken; the name lookup is the fallback.
						LogisticsVariant* pVariant = nullptr;
						const char* pilotKey = pMover->getPilot() ? pMover->getPilot()->getPortraitKey() : nullptr;
						for ( DeployedMechSnapshot& snap : deployedMechSnapshot )
						{
							if ( !snap.recovered && snap.pVariant && pilotKey && mc2::str::iequals( snap.pilotFile, mc2::str::from_c( pilotKey ) ) &&
							     mc2::str::iequals( snap.variantName, mc2::str::from_c( vname ) ) )
							{
								snap.recovered = true;   // two mechs of one variant take one snapshot each
								pVariant = snap.pVariant;
								break;
							}
						}
						if ( !pVariant )
							pVariant = getVariant( vname ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
						if ( !pVariant )
						{
							for ( const DeployedMechSnapshot& snap : deployedMechSnapshot )   // a runtime variant absent from the base CSVs
								if ( snap.pVariant && mc2::str::iequals( snap.variantName, mc2::str::from_c( vname ) ) ) { pVariant = snap.pVariant; break; }
						}
						if ( !pVariant )
						{
							// A missing variant cannot be restored to inventory.
							mc2::fmt::print_out( "[LOGISTICS] setMissionCompleted: no variant for surviving mech '{}' -- mech lost\n",
							        mc2::fmt::safe(vname) );
							fflush( stdout );
						}
						if ( pVariant )
						{
							addMechToInventory( pVariant, ForceGroupCount++, pPilot, base, highlight1, highlight2 );
							if ( keepDamage ) inventory.back()->damage = mc2::extra::damageOf( *static_cast<BattleMech*>( pMover ) );
							if ( pPilot && !footHidden( pVariant ) )   // a hidden foot unit takes no pilot
								pPilot->setUsed( true );

						}
					}
				}

  				if ( pPilot )
				{
					pPilot->update( pMover->getPilot() );
					if ( keepWounds ) pPilot->wounds = std::clamp( static_cast<int>( pMover->getPilot()->getWounds() ), 0, mc2::extra::maxWounds );

				}
			}
		}
	}
	if ( keepWounds )
		for ( LogisticsPilot& p : pilots )
			p.wounds = std::max( 0, p.wounds - static_cast<int>( p.isUsed() ? missionInfo->linear().healUsed : missionInfo->linear().healRested ) );

	// A converted campaign (MC1: its [Linear] keys) shows the shop of the mission it goes on to when the result page is left, not the one of
	// the mission just won: the purchase list follows the next mission's file now. Stock MC2 refreshes at the mission pick and keeps its
	// "new mechs" mark, so it is left alone.
	if ( !MPlayer && ( missionInfo->linear().vehiclesOnce || missionInfo->linear().saveExtra || missionInfo->linear().stock ) && mechBayDataReady() && !missionInfo->campaignOver() )
		updateAvailability();
#endif
}

// 1196: offered after a lost mission of a mod's campaign; the stock campaigns, solo missions, careers and matches never see it.
bool LogisticsData::maySkipLostMission() const
{
	return !career.active() && !careerTrip && !PlayerFrontEnd::activeModId().empty() && missionInfo && missionInfo->canSkipMission();
}

void LogisticsData::markPurchaseFilesAtMissionStart()
{
	if ( missionInfo )
		missionInfo->markPurchaseFilesAtMissionStart();
}

// Go on after a loss: the mission counts as done and is paid nothing. Never setMissionCompleted() here: it pays the objectives and settles
// the pilots and mechs. The lance, the pilots and the money stay as they are for a retry; Logistics writes the autosave after this.
bool LogisticsData::skipLostMission()
{
	if ( !maySkipLostMission() || !missionInfo->skipMission() )
		return false;
	if ( PlayerFrontEnd::activeModId() == "mw4_campaign" )
		extra.set( "taken", "" );  // Go On bypasses the result page exit action. Retry keeps the accepted contract.
	rpLedger.discard();							// as after any loss
	scriptMoney.held = 0;
	rpJustAdded = 0;
	pendingSalaries = pendingMaintenance = 0;	// no settlement without a win
	missionInfo->weaponSupply.bought.clear();	// the shop refills for the next mission, as after a win
	// The purchase list follows the next mission's file here too, not the lost mission's (as after a win above).
	if ( ( missionInfo->linear().vehiclesOnce || missionInfo->linear().saveExtra || missionInfo->linear().stock ) && mechBayDataReady() && !missionInfo->campaignOver() )
		updateAvailability();
	return true;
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
