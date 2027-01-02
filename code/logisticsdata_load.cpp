// LogisticsData: reading and checking a campaign save -- validate, load, the saved variants and their preflight, and the owned mechs.
// Declared in the class headers; shared names in logisticsdata_internal.h.
#include "../mclib/campaign_mod_catalogue.h"
#include "campaign_extra_game.h"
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
#include "gvehicl.h"
#include "objmgr.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/utils/mc2log.h"

#include <optional>
#include <algorithm>
#include <filesystem>
#include <format>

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

void restoreCampaignGlobalVars(const int (&in)[16]);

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


