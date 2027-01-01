#include "Platform/Clock.hpp"
#include "steady_ticks.h"
#include "utils/mc2log.h"
// LogisticsData: the front-end data load (components, pilots, variants, vehicles), the smart-load gate and the mission availability queries.
// Declared in the class headers; shared names in logisticsdata_internal.h.
#include <memory>
#include <filesystem>
#include <cstdio>
#include "logisticsdata_internal.h"
#include "logistics_ui_guards.h"
#include "mc2fmt.h"
#include "content_error.h"
#include "logistics_csv.h"
#include "purchase_catalog.h"
#include "economy_rules.h"
#include "game_rules.h"
#include "campaign_mods.h"
#include "compbas_changes.h"
#include "vfs.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "package_chassis.h"
#include "mech_bodies.h"
#include "ui_profile_registry.h"
#include "unit_display_name.h"
#include "chassis_vehicle_detect.h"
#include "../GameOS/gameos/gos_render.h"
#include "../GameOS/gameos/loading_pump_meter.h"
#include "../GameOS/gameos/utils/mc2log.h"

#include <chrono>
#include <tracy/Tracy.hpp>


// SMART-LOAD-1: defer mech-bay data (components/pilots/variants) until first mech-bay accessor.
// SMART-LOAD-DEFAULT-ON-1: default flipped ON (was default-OFF). Kill-switch preserved --
// MC2_SMART_LOAD=0 (or any leading-zero/false value) restores legacy eager LogisticsData::init().
// Only affects the interactive splash->logistics->mech-bay flow (Logistics::initializeLogData(),
// code/logistics.cpp:248); smoke/tier1's justStartMission fast-path (mechcmd2.cpp:1813) calls
// Mission::init() directly and never touches LogisticsData, so this flip is a no-op for smoke
// mission_ready_ms -- validated via soak on the real splash/logistics path instead.
static const bool s_smartLoad      = mc2::gate::get<"MC2_SMART_LOAD">();   // default ON
static const bool s_smartLoadTrace = false;

#define SMART_LOAD_TRACE_LOG(fmt, ...) do { \
    if (s_smartLoadTrace) { printf("[SMART_LOAD] " fmt "\n", ##__VA_ARGS__); fflush(stdout); } \
} while(0)

//*************************************************************************************************
void LogisticsData::init()
{
	if ( s_smartLoad ) {
		// gate ON: full init on demand -- idempotent via phase flags
		initPhaseA();
		ensureMechBayDataLoaded("init");
		return;
	}

	if ( std::ssize(components) ) // already been initialized
	{
		return;
	}

#define LOG_INIT_TIME(label) do { \
	if ( false ) { \
		ULONGLONG _t = mc2::time::ticks64(); \
		printf("[LOGISTICS_INIT] " label " t=%llums\n", static_cast<unsigned long long>(_t)); fflush(stdout); \
	} } while(0)

	LOG_INIT_TIME("begin");
	initComponents();
	LOG_INIT_TIME("after_initComponents");
	initPilots();
	LOG_INIT_TIME("after_initPilots");
	initVariants();
	LOG_INIT_TIME("after_initVariants");

	missionInfo = std::make_unique_for_overwrite<LogisticsMissionInfo>();
	campaignSoldKey.clear(); campaignSoldStems.clear();

	FitIniFile file;
	if ( file.open( "data" PATH_SEPARATOR "campaign" PATH_SEPARATOR "campaign.fit" ) != NO_ERR )
	{
		Assert( 0, 0, "coudln't find the campaign file\n" );
	}
	// A campaign file that does not init or lists no mission leaves the current mission unset (missionNames would be uninitialised).
	if ( !missionInfo->init( file ) )
		MC2_LOG(Io, Error, "campaign: the default campaign file could not be initialized, no current mission is set");
	else
	{
		int count = 32;
		const char* missionNames[32];
		missionInfo->getAvailableMissions( missionNames, count );
		if ( count < 1 )
			MC2_LOG(Io, Error, "campaign: the default campaign lists no available mission, no current mission is set");
		else
		{
			bool selected = false;
			for ( int i = 0; i < count && i < 32 && !selected; ++i )
				selected = static_cast<bool>( setCurrentMission( missionNames[i] ) );
			if ( !selected )
				MC2_LOG(Io, Error, "campaign: the default campaign lists no selectable mission, no current mission is set");
		}
	}
	LOG_INIT_TIME("after_setCurrentMission_updateAvailability");

#undef LOG_INIT_TIME
}

//*************************************************************************************************
// SMART-LOAD-1: Phase A only -- loads campaign tree (missionInfo), skips mech-bay data.
// Gate OFF falls through to full init().
bool equipmentAddPublishes();   // also read by the cross-mod save probe (logisticsdata_save.cpp)
void LogisticsData::initFast()
{
	if ( !s_smartLoad ) { init(); return; }
	SMART_LOAD_TRACE_LOG("initFast: Phase A only");
	initPhaseA();
	// Same guard as prepareMechBayData: with equipment_add mounted the catalog waits for its first accessor, under final layers.
	if ( !equipmentAddPublishes() ) startPhaseB();
}

void LogisticsData::initPhaseA()
{
	if ( m_phaseAComplete ) return;
	SMART_LOAD_TRACE_LOG("Phase A begin");

	missionInfo = std::make_unique_for_overwrite<LogisticsMissionInfo>();
	campaignSoldKey.clear(); campaignSoldStems.clear();
	FitIniFile file;
	if ( file.open( "data" PATH_SEPARATOR "campaign" PATH_SEPARATOR "campaign.fit" ) != NO_ERR )
		Assert( 0, 0, "coudln't find the campaign file\n" );
	if ( !missionInfo->init( file ) )
		MC2_LOG(Io, Error, "campaign: the default campaign file could not be initialized, no current mission is set");
	else
	{
		int count = 32;
		const char* missionNames[32];
		missionInfo->getAvailableMissions( missionNames, count );
		if ( count < 1 )
			MC2_LOG(Io, Error, "campaign: the default campaign lists no available mission, no current mission is set");
		else
		{
			bool selected = false;
			for ( int i = 0; i < count && i < 32 && !selected; ++i )
				// setCurrentMission skips updateAvailability while !m_phaseBComplete
				selected = static_cast<bool>( setCurrentMission( missionNames[i] ) );
			if ( !selected )
				MC2_LOG(Io, Error, "campaign: the default campaign lists no selectable mission, no current mission is set");
		}
	}

	m_phaseAComplete = true;
	SMART_LOAD_TRACE_LOG("Phase A done");
}

// Phase B: loads components/pilots/variants and runs the first availability pass.
// No-op if gate OFF or already done. Only marks success at the end (retry-safe).
void LogisticsData::ensureMechBayDataLoaded( mc2::czstring trigger )
{
	ZoneScopedN("LogisticsData::ensureMechBayDataLoaded");
	if ( !s_smartLoad || m_phaseBComplete ) return;
	initPhaseA(); // must be done before Phase B
	SMART_LOAD_TRACE_LOG("Phase B begin trigger=%s", trigger ? trigger : "?");
	startPhaseB();
	{
		ZoneScopedN("Prewarm.Finish");
		mc2::prewarm::finish(m_phaseBJob, [] { graphics::pump_loading_events(); });
	}
	if (mc2_diag::tagRequested("MECH_PARSE"))
		std::printf("[PREWARM_LOGISTICS v1] trigger=%s max_step_ms=%.3f\n", trigger ? trigger : "?", m_phaseBJob->maxStepMs);
}

// The catalog build publishes the weapon table and the equipment ADD rows (globals no layer switch takes back) when this is true.
bool equipmentAddPublishes()
{
	return equipmentPackageAccessAllowed(
		mc2UnitProfileDataEnabled() && mc2EquipmentAddEnabled(),
		ModCapabilityMounted("equipment_add"),
		mc2::gate::state<"MC2_EQUIPMENT_ADD">() == mc2::gate::Tri::Off);
}

void LogisticsData::prepareMechBayData()
{
	// With equipment_add mounted the build waits for the click: the menu must not publish those globals before the layers are final.
	if ( !s_smartLoad || m_phaseBComplete || m_phaseBJob || equipmentAddPublishes() ) return;
	initPhaseA();
	startPhaseB();
}

bool LogisticsData::mechBayDataReady() const
{
	return !s_smartLoad || m_phaseBComplete;
}

void LogisticsData::startPhaseB()
{
	if (m_phaseBComplete || m_phaseBJob) return;
	auto sequence = std::make_shared<mc2::prewarm::Sequence>(loadPhaseB());
	m_phaseBJob = mc2::prewarm::service().submitMain([sequence] {
		ZoneScopedN("Prewarm.LogisticsStep");
		return sequence->step();
	});
}

bool LogisticsData::purchaseAllNow()
{
	return mc2::rules::campaignToggle( "@purchase-all", mc2::gate::get<"MC2_PURCHASE_ALL">() );
}

mc2::prewarm::Sequence LogisticsData::loadPhaseB()
{

	auto components = loadComponents();
	while (components.step()) co_yield 0;
	auto pilots = loadPilots();
	while (pilots.step()) co_yield 0;
	auto sequence = loadVariants();
	while (sequence.step()) co_yield 0;

	co_yield 0;
	// First availability pass now that variants/components are populated
	updateAvailability();
	resourcePoints = missionInfo->getCurrentRP();

	m_phaseBComplete = true;
	SMART_LOAD_TRACE_LOG("Phase B done");
}

//*************************************************************************************************
void LogisticsData::initComponents()
{
	auto sequence = loadComponents();
	while (sequence.step()) {}
}

mc2::prewarm::Sequence LogisticsData::loadComponents()
{
	char componentPath[256];
	strcpy( componentPath, objectPath );
	strcat( componentPath, "compbas.csv" );

	
	File componentFile;
	if ( componentFile.open( componentPath ) != NO_ERR )
		STOP(( "LogisticsData::initComponents: unable to open %s", componentPath ));

	auto data = std::make_unique_for_overwrite<BYTE[]>(componentFile.getLength());

	componentFile.read( data.get(), componentFile.getLength() );


	File dataFile;
	dataFile.open( reinterpret_cast<char*>(data.get()), componentFile.getLength() );

	componentFile.close();
	
	BYTE line[1025];
	char* pLine = reinterpret_cast<char*>(line);

	// skip the first line
	dataFile.readLine(line, 1024);

	int		Ammo[512];
	memset( Ammo, 0, sizeof ( int ) * 512 );


	int counter = 0;
	auto changes = mc2::components::loadCompbasChanges( componentPath );
	while(true)
	{
		int result = dataFile.readLine( line, 1023 );

		if ( result < 2 || result == READ_PAST_EOF_ERR || result > 1024  )
			break;
		mc2::components::applyCompbasChanges( changes, pLine, sizeof(line) );

		components.emplace_back();

		LogisticsComponent& tmp = components.back();

		if ( !tmp.init( pLine ) ) // failure
		{
			if ( mc2::logistics_ui::ammoIndexValid( counter, 512 ) )
				Ammo[counter] = static_cast<long>(tmp.getRecycleTime());
			components.pop_back();
		}

		counter++;
		co_yield 0;
	}
	
	// fix up ammo
	for (auto & component : components)
	{
		if (component.getAmmo() )
		{
			component.setAmmo( mc2::logistics_ui::ammoIndexValid( component.getAmmo(), 512 ) ? Ammo[component.getAmmo()] : 0 );
		}
	}

	data.reset();

	// EQUIP-ADD-FILL-1 (S2): second consumer of the ADD pass -- the filled rows
	// are NOT in compbas.csv, so append them here too (gate OFF -> empty list).
	// Cold logistics constructs variants before Mission::init. Materialize ADD
	// rows now using the same table, sensor scale and overlay order as missions.
	// Without an ADD-enabled package (or explicit legacy gates), stock is untouched.
	const bool equipmentAdd = equipmentAddPublishes();
	if (equipmentAdd && !MasterComponent::masterList)
	{
		FullPathFileName gameSystemPath;
		gameSystemPath.init(missionPath, "gamesys", ".fit");
		FitIniFile gameSystem;
		float sensorRange = 0.0f;
		if (gameSystem.open(gameSystemPath) != NO_ERR ||
			gameSystem.seekBlock("General") != NO_ERR ||
			gameSystem.readIdFloat("BaseSensorRange", sensorRange) != NO_ERR)
			STOP(("LogisticsData::initComponents: missing BaseSensorRange in %s", static_cast<const char*>(gameSystemPath)));
		if (MasterComponent::loadMasterList(componentPath, 255, sensorRange) != NO_ERR)
			STOP(("LogisticsData::initComponents: unable to load %s", componentPath));
		overlayGeneratedEquipmentStatsIfEnabled();
		applyEquipmentAddFillIfEnabled(sensorRange);
		buildAndDumpEquipmentRegistryIfEnabled();
		dumpFireExecutorProofIfEnabled();
	}

	appendEquipmentAddFillComponents();
}

//*************************************************************************************************
// EQUIP-ADD-FILL-1 (S2): append a LogisticsComponent for every row the gated
// ADD pass materialized in masterList, parsed from the SAME synthesized compbas
// line (so both consumers see identical stats), with the mechlab display name
// taken from the def's DisplayName (a new id has no string-table entry).
// IDEMPOTENT (skips ordinals already present) and re-called from
// updateAvailability, because the ADD pass runs at the loadMasterList seam which
// can land AFTER the one-shot initComponents() in the splash->logistics flow.
// Gate OFF or pass not run -> equipmentAddFillRows() empty -> exact no-op.
void LogisticsData::appendEquipmentAddFillComponents()
{
	const std::vector<EquipmentAddFillRow>& rows = equipmentAddFillRows();
	if ( rows.empty() )
		return;

	for ( size_t i = 0; i < rows.size(); ++i )
	{
		const EquipmentAddFillRow& r = rows[i];

		bool present = false;
		for ( auto iter = components.begin(); iter != components.end(); ++iter )
		{
			if ( (*iter).getID() == r.ordinal ) { present = true; break; }
		}
		if ( present )
			continue;

		char lineBuf[1024];
		strncpy( lineBuf, r.csvLine.c_str(), 1023 );
		lineBuf[1023] = 0;

		components.emplace_back();
		LogisticsComponent& tmp = components.back();
		if ( !tmp.init( lineBuf ) )
		{
			// icon column is validated by the ADD pass, so this is unexpected --
			// surface it rather than half-materializing the item.
			mc2::fmt::print_out( "[EQUIP-ADD] logistics consumer REJECTED synthesized row (id={} ordinal={:d}) -- item absent from mechlab\n",
					r.qualifiedId.c_str(), mc2::fmt::as_i32(r.ordinal) );
			components.pop_back();
			continue;
		}
		tmp.setDisplayName( r.displayName.c_str() );

		// Mirror of the initComponents() ammo fixup: the CSV Ammo column holds
		// the ammo row's ordinal; logistics wants ammo-per-ton from that row.
		if ( tmp.getAmmo() && MasterComponent::masterList &&
			 r.ammoMasterId > 0 && r.ammoMasterId < MasterComponent::numComponents )
		{
			tmp.setAmmo( MasterComponent::masterList[r.ammoMasterId].getAmmoPerTon() );
		}

		mc2::fmt::print_out("[EQUIP-ADD] mechlab row appended: id={} ordinal={:d} name=\"{}\"\n", r.qualifiedId.c_str(), mc2::fmt::as_i32(r.ordinal), r.displayName.c_str());
	}
}

//*************************************************************************************************
// WHAT: empties the pilot roster. WHY: every mech of the inventory holds a LogisticsPilot* into it, so the roster may only go once the inventory is empty; a caller
// that breaks that order would leave the mechs pointing at freed elements, so the pointers are cleared first and the event is logged.
void LogisticsData::clearPilots()
{
	if ( !inventory.empty() )
	{
		MC2_LOG(Io, Warn, "logistics: the pilot roster is cleared while the inventory holds {} mechs; their pilots are unassigned", std::ssize( inventory ));
		for ( const auto& pMech : inventory )
			pMech->setPilot( nullptr );
	}
	pilots.clear();
}

//*************************************************************************************************
void LogisticsData::initPilots()
{
	auto sequence = loadPilots();
	while (sequence.step()) {}
}

mc2::prewarm::Sequence LogisticsData::loadPilots()
{

	clearPilots();

	char pilotPath[256];
	strcpy( pilotPath, objectPath );
	strcat( pilotPath, "pilots.csv" );

	
	File pilotFile;
	pilotFile.open( pilotPath );

	BYTE pilotFileName[256];

	int id = 1;
	int skipped = 0;

	while( !pilotFile.eof() )
	{
		pilotFile.readLine( pilotFileName, 255 );
		char* name = logistics_csv::pilotFileName(reinterpret_cast<char*>(pilotFileName));
		if ( !*name )
		{
			++skipped;
			continue;
		}

		LogisticsPilot tmpPilot;
		pilots.push_back( std::move(tmpPilot) );
		LogisticsPilot& pilot = pilots.back();
		pilot.id = id;

		if ( !pilot.init( name ) )
		{
			pilots.pop_back();
			++skipped;
		}

		id++;
		co_yield 0;

	}

	mc2::fmt::print_out("[PILOTS] loaded={:d} skipped={:d} roster={}\n", mc2::fmt::as_i32(static_cast<int>(std::ssize(pilots))), mc2::fmt::as_i32(skipped), mc2::fmt::safe(pilotPath));
}

// Reads the "File Name" cell; false (row to skip) when it is empty or >= 256 chars, since copyString then leaves the buffer unterminated.
static bool readCsvFileName( CSVFile& f, int row, char* out, size_t cap )
{
	out[0] = '\0';
	long result = f.readString( row, 1, out, cap );
	if ( result == NO_ERR )
		return true;
	out[0] = '\0';
	if ( result == -2 )
		mc2::content::error( mc2::content::Kind::MissionData, "Buildings.csv", "File Name cell over 255 chars, row skipped" );
	return false;
}

void LogisticsData::initVariants()
{
	auto sequence = loadVariants();
	while (sequence.step()) {}
}

mc2::prewarm::Sequence LogisticsData::loadVariants()
{
	graphics::begin_variant_load();
	struct PumpReport { ~PumpReport() { graphics::end_variant_load(); } } pumpReport;
	char variantPath[256];
	strcpy( variantPath, artPath );
	strcat( variantPath, "buildings.csv" );

	// ---- MC2_LOG_LOGISTICS diagnostics (instrumentation only, no behavior change) ----




	CSVFile variantFile;
	variantFile.open( variantPath );

	FullPathFileName pakPath;
	pakPath.init( objectPath, "Object2", ".pak" );

	PacketFile pakFile;
	
	if ( NO_ERR !=pakFile.open( pakPath ) )
	{
		char errorStr[256];
		mc2::fmt::to_buf(errorStr, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(pakPath)));
		Assert( 0, 0, errorStr );
	}


	char variantFileName[256];
	char variantFullPath[1024];

	int chassisID = 0;

	char tmpStr[256];

	struct MechJob {
		std::string path;
		long fitID;
		float scale;
		int chassisId;
		std::string freeName;
		LogisticsChassis* chassis = nullptr;
		std::vector<std::unique_ptr<LogisticsVariant>> varList;
		bool package = false;
		bool compat = false;	// a compat-kit chassis with no stock table row; skipped unless it parses as a chassis CSV
	};
	std::vector<MechJob> mechJobs;

	int i = 1;
	while( true )
	{
		graphics::pump_loading_events();
		co_yield 0;
		long fitID;
		long nameID = 0;
		char freeName[256] = "";
		// The NameID cell also takes free text: that is the chassis' display name, not a slot number.
		mc2::names::readNameCell( variantFile, i, 3, nameID, freeName, sizeof( freeName ) );

		int retVal = variantFile.readString( i, 4, tmpStr, 256 );
		
		if ( retVal != 0 )
			break;

		if ( !S_stricmp( tmpStr, "VEHICLE" ) )
		{
			float scale = 1;
			variantFile.readFloat( i, 11, scale );
			if (scale <= 0) scale = 1;
			{
				variantFile.readLong( i, 5, fitID );
				char csvName[256] = "";
			if ( readCsvFileName( variantFile, i, csvName, sizeof( csvName ) ) )
				addVehicle( fitID, pakFile, scale, nameID, csvName, freeName );
			}
			i++;
			continue;
		}
		if ( S_stricmp( tmpStr, "MECH" ) )
		{
		
			float scale;
			if ( NO_ERR == variantFile.readFloat( i, 11, scale ) && scale )
			{
				variantFile.readLong( i, 5, fitID );
				char csvName[256] = "";
				if ( readCsvFileName( variantFile, i, csvName, sizeof( csvName ) ) )
					addBuilding( fitID, pakFile, scale, csvName );
			}
			
			i++;
			continue;

		}
		
		float scale;
		long scaleReadResult = variantFile.readFloat( i, 11, scale );
		// ENCYCLO-3D-2: an EMPTY "Mechlopedia Scale" cell reads back as
		// NO_ERR + 0.0 (stock Buildings.csv leaves it blank for every mech),
		// so the != NO_ERR fallback never fired and every chassis carried
		// scale 0 -> SimpleCamera framed a zero-scaled mech -> black preview.
		// Blank/zero means "default", same as the buildings branch's `&& scale`.
		if ( NO_ERR != scaleReadResult || scale <= 0.0f )
			scale = 1.0;

		if ( !readCsvFileName( variantFile, i, variantFileName, 256 ) )
		{
			i++;
			continue;
		}

		// ENCYCLO-3D-2 diagnostic: what does the buildings.csv scale column
		// actually yield per mech row? (fresh-boot chassis scale observed 0.0)
		if ( mc2::gate::get<"MC2_LOG_PREVIEW">() )
		{
			if ( bool f = mc2::log::enabled(mc2::log::Cat::Ui, mc2::log::Level::Info) )
			{
				MC2_LOG(Ui, Info, "[ENCYCLO] initVariants row={:d} mech={} readResult={:d} scale={:.3f}", mc2::fmt::as_i32(i), mc2::fmt::safe(variantFileName), mc2::fmt::as_i32(scaleReadResult), scale);

			}
		}

		variantFile.readLong( i, 5, fitID );

		strcpy( variantFullPath, objectPath );
		strcat( variantFullPath, variantFileName );
		strcat(  variantFullPath, ".csv" );
		(void)S_strlwr( variantFullPath );

		mechJobs.push_back({ variantFullPath, fitID, scale, chassisID++ });
		mechJobs.back().freeName = freeName;

		i++;

	}

	do { if (false && mc2_diag::tagRequested("LOGISTICS")) MC2_LOG(Ui, Info, "[LOGISTICS] initVariants: vehicles={:d} buildings={:d} object2.pak packets={:d}", mc2::fmt::as_i32(static_cast<int>(std::ssize(vehicles))), mc2::fmt::as_i32(static_cast<int>(std::ssize(buildings))), mc2::fmt::as_i32(static_cast<int>(pakFile.getNumPackets()))); } while (0);

	// BT2018-FIRST-CLASS P3: package chassis (mods with the package_chassis capability) append
	// after every buildings.csv row, so stock chassis keep their ids and order. Their fitID is
	// the runtime object-type number the registry allocated after the last Object2.pak packet.
	co_yield 0;
	packageChassisEnsureRegistry(pakFile.getNumPackets(), mc2pkg::kPackageTypeLimit);
	(void)mc2::bodies::catalogue();   // read once here so the table exists before the menus ask for it
	for (const mc2pkg::PackageChassis& pc : packageChassisAll())
	{
		if (pc.objTypeNum < 0)
			continue;
		std::string csvPath = std::string(objectPath) + pc.stem + ".csv";
		for (char& ch : csvPath) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		mechJobs.push_back({ csvPath, pc.objTypeNum, pc.scale, chassisID++ });
		mechJobs.back().package = true;
	}

	// A campaign mod's own chassis (docs/campaign-shell.md): their CSV and object type are in the mod, buildings.csv has no row for them. A mod
	// could bring its own buildings.csv, but that would hide the rows of every pack below it.
	if ( FitIniFile own; fileExists( "data/defs/purchase/chassis.fit" ) && NO_ERR == own.open( "data/defs/purchase/chassis.fit" ) && NO_ERR == own.seekBlock( "Chassis" ) )
	{
		for ( int n = 0; n < 255; ++n )
		{
			char stem[128] = "";
			long type = -1;
			if ( NO_ERR != own.readIdString( std::format( "Unit{}", n ).c_str(), stem, sizeof( stem ) - 1 ) ) break;
			own.readIdLong( std::format( "FitID{}", n ).c_str(), type );
			if ( type < 0 || type >= pakFile.getNumPackets() || std::string_view( stem ).find_first_of( "/\\:" ) != std::string_view::npos )
			{
				MC2_LOG(Io, Warn, "logistics: chassis.fit names {} with object type {}, which this install does not have; skipped", stem, type);
				continue;
			}
			// The mod's number wins over the table's: a pack's buildings.csv counts in another object2.pak.
			const auto known = std::ranges::find_if( mechJobs, [&]( const auto& job ) { return mc2purchase::sameStem( std::filesystem::path( job.path ).stem().string(), stem ); } );
			if ( known != mechJobs.end() ) { known->fitID = type; continue; }
			mechJobs.push_back( { mc2::str::ascii_lower( std::string( objectPath ) + stem + ".csv" ), type, 1.0f, chassisID++ } );
			mechJobs.back().compat = true;   // checked to be a chassis file before it is read
		}
	}

	// Purchase All with an MC2X/MCO compat kit on a stock campaign: the kit's mech chassis the stock table does not own
	// (vfs mounts their CSVs beside the kit's art) join as extra chassis. They need no table row: a fitID past the pak is
	// a CSV-stub object type, and the mission spawns the chosen CSV (mission_movers.cpp). Without Purchase All nothing is added.
	// A loading save brings its own answer (savePurchaseAll): its rules are published only after the whole save is accepted.
	co_yield 0;
	const bool purchaseAllCompat = savePurchaseAll.value_or( purchaseAllNow() );
	catalogBuild = { .purchaseAll = purchaseAllCompat };
	// A loading save that owns a compat-kit chassis needs it in the catalog without Purchase All: only those stems join (savedChassisWanted).
	// The kit is looked through without Purchase All too, to know whether switching it on would add a mech at all (catalogNeedsRebuild).
	if ( !mc2::gate::isNonEmpty<"MC2_ACTIVE_MOD">() )
	{
		std::vector<std::string> candidates, taken;
		for ( const auto& job : mechJobs )
			taken.push_back( std::filesystem::path( job.path ).stem().string() );
		for ( const mc2pkg::PackageChassis& pc : packageChassisAll() )
			taken.push_back( pc.stem );
		for ( const auto& entry : mc2::vfs::enumerate( "data/objects/", ".csv" ) )
			if ( mc2::mods::stockCompatModels( true, entry.mountName ) )
				candidates.emplace_back( mc2purchase::objectCsvStem( entry.key ) );
		long nextType = pakFile.getNumPackets();
		for ( const mc2pkg::PackageChassis& pc : packageChassisAll() )
			nextType = std::max( nextType, pc.objTypeNum + 1 );
		for ( const std::string& stem : mc2purchase::compatOnlyStems( candidates, taken ) )
		{
			if ( stem.empty() || nextType >= mc2pkg::kPackageTypeLimit )
				continue;
			if ( std::none_of( savedChassisWanted.begin(), savedChassisWanted.end(), [&]( std::string_view want ) { return mc2purchase::sameStem( stem, want ); } ) )
			{
				( purchaseAllCompat ? catalogBuild.addedByPurchaseAll : catalogBuild.leftOut ) = true;
				if ( !purchaseAllCompat )
					continue;
			}
			mechJobs.push_back({ std::string(objectPath) + stem + ".csv", nextType++, 1.0f, chassisID++ });
			mechJobs.back().compat = true;
		}
	}

	// The mech CSVs are parsed on this thread, one after another. WHY: a FastFile archive reads through one shared FILE*
	// (seek then read) and one shared LZ buffer, so parsing them concurrently let one thread's seek land between another's
	// seek and read. Under host load a chassis file then failed to parse, its variants were missing, and every mech of that
	// variant got the 10 C-Bill fallback in Mech::init (mc2_16 save, BUGS-FOUND-FIXED).
	const auto parseStart = std::chrono::steady_clock::now();
	using Clock = std::chrono::steady_clock;
	// The first chassis init builds the tables it reads once (unit table, UI profiles, string table): each in a step of its own, so the
	// menu slice that pays for it is named in the log and no later step carries it.
	const auto warmLap = [](const char* what, const Clock::time_point since) {
		MC2_LOG(Io, Info, "logistics: warm {} {} ms", what, std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - since).count());
	};
	co_yield 0;
	{ const auto t = Clock::now(); (void)mc2purchase::unitTable(); warmLap("unit table", t); }
	co_yield 0;
	{ const auto t = Clock::now(); (void)uiProfileForChassis("warm.csv"); warmLap("ui profiles", t); }
	co_yield 0;
	{ const auto t = Clock::now(); (void)cLoadString(IDS_VERY_LIGHT, 256); warmLap("string table", t); }
	co_yield 0;
	struct ParseLaps { Clock::duration open{}, chassis{}, variants{}, maxStep{}; int files = 0; };
	ParseLaps laps[2]; // Stock and package timings remain separately attributable.
	auto& pumpScope = mc2::loadpump::meter.variants;
	pumpScope.mark(mc2::platform::TicksMilliseconds(), "initVariants.parse");
	for (auto& job : mechJobs) {
		auto& lap = laps[job.package ? 1 : 0];
		++lap.files;
		graphics::pump_loading_events();
		co_yield 0;
		const auto openStart = Clock::now();
		CSVFile mechFile;
		long openResult = mechFile.open(job.path.c_str());
		if (openResult != NO_ERR) {
			// Stock names the chassis "jevelin"; packs ship "javelin.csv" (mc2purchase::aliasStem).
			const std::string alias = mc2purchase::aliasChassisPath(job.path);
			if (!alias.empty() && mechFile.open(alias.c_str()) == NO_ERR) {
				job.path = alias;
				openResult = NO_ERR;
			}
		}
		const auto chassisStart = Clock::now();
		lap.open += chassisStart - openStart;
		lap.maxStep = std::max(lap.maxStep, chassisStart - openStart);
		if (openResult != NO_ERR)
		{
			MC2_LOG(Io, Warn, "logistics: mech file {} did not open (error {:#x}); its chassis and variants are skipped", job.path, static_cast<unsigned long>(openResult));
			continue;
		}

		if ( job.compat )
		{
			// Not every CSV in a kit is a chassis (pilots, effects, component lists).
			if ( !chassisCsvLooksLikeChassis( mechFile ) )
			{
				MC2_LOG(Io, Info, "logistics: compat CSV {} is not a chassis CSV; skipped", job.path);
				continue;
			}
		}
		job.chassis = new LogisticsChassis();
		job.chassis->init(&mechFile, job.chassisId);
		job.chassis->setFitID(job.fitID);
		job.chassis->setScale(job.scale);
		if ( mc2::names::usable( job.freeName ) ) job.chassis->setAuthoredName( job.freeName );
		const auto variantStart = Clock::now();
		lap.chassis += variantStart - chassisStart;
		lap.maxStep = std::max(lap.maxStep, variantStart - chassisStart);

		int row = 23;
		char buffer[256];
		int varCount = 0;
		while (NO_ERR == mechFile.readString(row, 2, buffer, 256)) {
			graphics::pump_loading_events();
			const auto singleVariantStart = Clock::now();
			auto pVariant = std::make_unique_for_overwrite<LogisticsVariant>();
			if (0 == pVariant->init(&mechFile, job.chassis, varCount))
				job.varList.push_back(std::move(pVariant));
			else
			{
				MC2_LOG(Io, Warn, "logistics: mech file {} variant {} (CSV row {}) is malformed and is skipped", job.path, varCount, row);
			}
			varCount++;
			row += 97;
			const auto elapsed = Clock::now() - singleVariantStart;
			lap.maxStep = std::max(lap.maxStep, elapsed);
			lap.variants += elapsed;
			co_yield 0;
		}
	}
	// One line per load: the serial parse is on the startup (or first mech-bay) path, so its cost stays visible.
	MC2_LOG(Io, Info, "logistics: parsed {} mech files in {} ms", mechJobs.size(),
		std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - parseStart).count());
	// Serial merge in original buildings.csv order.
	for (auto& job : mechJobs) {
		co_yield 0;
		if (job.chassis && !(job.compat && job.chassis->isVehicle())) {
			// A vehicle's object fit (a package's chassisdef, else the pak packet or loose fit) holds its foot marks and the
			// IconIndex its in-mission picture uses: storage, purchase and deployment draw that same strip cell.
			{
				FitIniFile marks;
				bool open = false;
				if (job.chassis->isVehicle()) {
					const auto* package = job.chassis->getPackage();
					if (package && !package->fitPath.empty())
						open = NO_ERR == marks.open(package->fitPath.c_str());
					else if (job.fitID >= 0 && job.fitID < pakFile.getNumPackets() && NO_ERR == pakFile.seekPacket(job.fitID))
						open = pakFile.getPacketSize() && NO_ERR == marks.open(&pakFile, pakFile.getPacketSize());
					else
						open = openLooseChassisFit(marks, std::filesystem::path(job.path).stem().string());
				}
				job.chassis->setFoot(open ? LogisticsChassis::readFoot(marks, job.chassis->getMaxWeight(), job.chassis->isVehicle())
					: mc2::rules::footInfantry(job.chassis->getMaxWeight(), job.chassis->isVehicle(), true, true));
				if (open)
					job.chassis->readVehicleCell(marks);
			}
			// One object fit per chassis, opened on the first unarmed variant and shared by the rest.
			FitIniFile fit;
			bool tried = false, opened = false;
			for (auto& v : job.varList) {
				// A chassis CSV with no weapons at all may be a vehicle armed from its object fit.
				bool armed = false;
				{
					long n = 54;
					LogisticsComponent* comps[54];
					if (v->getComponents(n, comps) == 0)
						for (long c = 0; c < n && !armed; ++c) armed = comps[c] && comps[c]->isWeapon();
				}
				if (!armed && !tried) {
					tried = true;
					const auto openStart = Clock::now();
					const long packets = pakFile.getNumPackets();
					if (job.fitID >= 0 && job.fitID < packets) {
						if (NO_ERR == pakFile.seekPacket(job.fitID)) {
							const int fileSize = pakFile.getPacketSize();
							opened = fileSize && NO_ERR == fit.open(&pakFile, fileSize);
						}
					} else {
						opened = openLooseChassisFit(fit, std::filesystem::path(job.path).stem().string());
					}
					auto& lap = laps[job.package ? 1 : 0];
					const auto elapsed = Clock::now() - openStart;
					lap.open += elapsed;
					lap.maxStep = std::max(lap.maxStep, elapsed);
				}
				if (!armed && opened) v->addFitWeapons(fit);
				variants.push_back(std::move(v));
			}
		}
	}
	if (mc2_diag::tagRequested("MECH_PARSE")) for (int group = 0; group < 2; ++group) {
		const auto& lap = laps[group];
		MC2_LOG(Io, Info, "[MECH_PARSE v1] kind={} files={} open_ms={} chassis_ms={} variant_ms={} max_step_ms={}",
			group ? "package" : "stock", lap.files,
			std::chrono::duration_cast<std::chrono::milliseconds>(lap.open).count(),
			std::chrono::duration_cast<std::chrono::milliseconds>(lap.chassis).count(),
			std::chrono::duration_cast<std::chrono::milliseconds>(lap.variants).count(),
			std::chrono::duration_cast<std::chrono::milliseconds>(lap.maxStep).count());
	}


	// ---- post-load diagnostics ----
}

void LogisticsData::addVehicle( long fitID, PacketFile& objectFile, float scale, long nameID, std::string_view csvName, std::string_view freeName )
{
	// MCO buildings.csv VEHICLE rows use FitIDs (2000+) past the mod's object2.pak; like ObjectTypeManager, take
	// their definition from the loose data/objects/<File Name>.fit named by the CSV row instead of the pak packet.
	FitIniFile file;
	if ( fitID >= 0 && fitID < objectFile.getNumPackets() )
	{
		if ( NO_ERR != objectFile.seekPacket(fitID) )
			return;
		const int fileSize = objectFile.getPacketSize();
		if ( !fileSize || NO_ERR != file.open(&objectFile, fileSize) )
			return;
	}
	else if ( !openLooseChassisFit( file, csvName ) )
		return;

	auto pVehicle = std::make_unique<LogisticsVehicle>();
	pVehicle->init( file );
	pVehicle->setScale( scale );
	if ( nameID ) pVehicle->setNameID( nameID );
	if ( mc2::names::usable( freeName ) ) pVehicle->setAuthoredName( std::string( freeName ) );
	pVehicle->setFitID(fitID);
	pVehicle->ID = 32768 + static_cast<int>(vehicles.size());
	pVehicle->fileName = std::string(objectPath) + mc2::str::ascii_lower(csvName) + ".csv";
	// The purchase variant owns a separate chassis; the encyclopedia keeps this one.
	variants.push_back(std::make_unique<LogisticsVariant>(*pVehicle, 32768 + static_cast<int>(vehicles.size())));
	vehicles.push_back( std::move(pVehicle) );
}

bool LogisticsData::openLooseChassisFit( FitIniFile& file, std::string_view csvName ) const
{
	if ( csvName.empty() )
		return false;
	char path[1024];
	mc2::fmt::to_buf(path, "{}{}.fit", mc2::fmt::safe(static_cast<const char*>(objectPath)), mc2::fmt::safe(std::string(csvName).c_str()));
	S_strlwr( path );
	return NO_ERR == file.open( path );
}


//*************************************************************************************************
void LogisticsData::RegisterFunctions()
{
	

}

//*************************************************************************************************
void LogisticsData::UnRegisterFunctions()
{

}



// GetAvailableMissions( char** missionNames, long& count )
int LogisticsData::getAvailableMissions( const char** missionNames, long& count )
{
	int numberOfEm = 0;

	// first figure out how many there are
	missionInfo->getAvailableMissions( nullptr, numberOfEm );

	// next make sure the array is big enough
	if ( count < numberOfEm )
		return NEED_BIGGER_ARRAY;

	missionInfo->getAvailableMissions( missionNames, numberOfEm );
	count= numberOfEm;
	
	return 0;



}

int LogisticsData::missionPageCount() const { return missionInfo ? missionInfo->missionPageCount() : 1; }
int LogisticsData::missionPageIndex() const { return missionInfo ? missionInfo->missionPageIndex() : 0; }
void LogisticsData::cycleMissionPage( int step ) { if ( missionInfo ) missionInfo->cycleMissionPage( step ); }
void LogisticsData::showPageOfCurrentMission() { if ( missionInfo ) missionInfo->showPageOfCurrent(); }

int LogisticsData::getCurrentMissions( const char** missionNames, long& count )
{
	int numberOfEm = 0;

	// first figure out how many there are
	missionInfo->getCurrentMissions( nullptr, numberOfEm );

	// next make sure the array is big enough
	if ( count < numberOfEm )
		return NEED_BIGGER_ARRAY;

	numberOfEm = count;

	const long result = missionInfo->getCurrentMissions( missionNames, numberOfEm );
	if ( result != 0 )
	{
		count = 0;
		return static_cast<int>( result );
	}
	count= numberOfEm;
	
	return 0;



}

bool LogisticsData::getMissionAvailable( mc2::czstring missionName )
{
	return missionInfo->getMissionAvailable( missionName );
}


// SetCurrentMission( char* missionName )
std::expected<void, long> LogisticsData::setCurrentMissionAnyStage( mc2::czstring missionName )
{
	auto result = missionInfo->setMissionAnyStage( missionName );
	if ( result )
	{
		if ( !s_smartLoad || m_phaseBComplete ) {
			updateAvailability();
		}
		resourcePoints = missionInfo->getCurrentRP();
	}
	return result;
}

bool LogisticsData::isHomeCampaign() const
{
	return missionInfo && missionInfo->isHomeCampaign();
}

std::string LogisticsData::chosenCampaign() const
{
	return campaignChosen && missionInfo && !missionInfo->isHomeCampaign() ? mc2::career::campaignStem( missionInfo->getCampaignName() ) : std::string();
}

std::expected<void, long> LogisticsData::setContractMission( const std::string& missionName )
{
	auto result = missionInfo->setContractMission( missionName );
	if ( result )
	{
		if ( !s_smartLoad || m_phaseBComplete ) {
			updateAvailability();
		}
		resourcePoints = missionInfo->getCurrentRP();
	}
	return result;
}

std::expected<void, long> LogisticsData::setCurrentMission( mc2::czstring missionName )
{
	auto result = missionInfo->setNextMission( missionName );

	if ( result )
	{
		if ( !s_smartLoad || m_phaseBComplete ) {
			updateAvailability();
		}
		resourcePoints = missionInfo->getCurrentRP();
	}


	

	return result;
}

