#include "brain_execution_policy.h"
#include "mc2_stop_count.h"
#include "../GameOS/include/mc2_mission_scope.h"
#include "game_rules.h"
#include "content_error.h"
#include "content_limit.h"
#include "footprints.h"
#include "../GameOS/gameos/gos_render.h"
#include "../GameOS/gameos/gos_hdri.h"
#include "../GameOS/gameos/crash_content.h"   // crashbundle_note_vk
// Mission: Mission::init, the mission load sequence.
// Declared in the class headers; shared names in mission_internal.h.
#include "mission_internal.h"
#include "command_replay.h"
#include "net/runtime.h"
#include "net/session.h"
#include "net/sim_rules.h"
#include "net/user_paths.h"
#include "../GameOS/include/build_identity.h"
#include <array>
#include <chrono>
#include <filesystem>
#include "unit_owner.h"
#include "net/script_view.h"
#include "match_keys.h"
#include "Gates/render_options.h"
#include "Gates/sim_speed_memory.h"
#include "Gates/gate.h"
#include "render_view.h"
#include "unit_stance.h"
#include "Gates/gate_cold.h"   // str<>()
#include "mission_init_frame.h"
#include "tacmap.h"
#include "../GameOS/gameos/airfield_wear_table.h"
#include "mission_commander_team.h"
#include "mission_init_caps.h"
#include "script_reveal.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include <algorithm>
#include <new>


// SIM-SPEED-BUTTON-1: dev-shell `sim_speed [--value V]` command — get (no
// value) or set the runtime multiplier through the SAME setter the HUD speed
// tab uses. Registered from Mission::init; inert unless MC2_DEV_SHELL=1.
#include "../GameOS/gameos/gos_dev_shell.h"
#include "mc2fmt.h"
#include "appearance_rng.h"
#include "../GameOS/gameos/load_scope.h"
#include "../mclib/load_abort.h"
#include <exception>

using enum MissionLoadType;
static bool devShellSimSpeed(mc2::czstring paramsJson,
                             std::string& dataJsonOut, std::string& errorOut)
{
	// flat params object from our own client: {"value":"2"} or {}
	if (paramsJson)
	{
		const char* p = strstr(paramsJson, "\"value\"");
		if (p)
		{
			p = strchr(p + 7, ':');
			if (p)
			{
				++p;
				while (*p == ' ' || *p == '\t' || *p == '"') ++p;
				simSpeedSetMultiplier(static_cast<float>(atof(p)));
			}
		}
	}
	char buf[64];
	mc2::fmt::to_buf(buf, "{{\"multiplier\":{:.2f}}}", static_cast<double>(simSpeedGetMultiplier()));
	dataJsonOut = buf;
	(void)errorOut;
	return true;
}


namespace {
#ifndef MC2_RELEASE_VERSION
#define MC2_RELEASE_VERSION "unknown"
#endif
// What a recording header says about this game: the values a match compares, read where a match reads them.
mc2::replay::Identity replayIdentity() {
	mc2::replay::Identity identity;
	identity.content = [] {
		const auto began = std::chrono::steady_clock::now();
		std::size_t files = 0;
		std::uint64_t bytes = 0;
		auto digest = mc2::net::replayContent(files, bytes);
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
		std::fprintf(stderr, "[REPLAY_CONTENT v1] files=%zu bytes=%llu ms=%lld\n", files,
			static_cast<unsigned long long>(bytes), static_cast<long long>(ms));
		std::fflush(stderr);
		return digest;
	};
	identity.rows = [] {
		return std::vector<std::pair<std::string, std::string>>{
			{"release", MC2_RELEASE_VERSION},
			{"commit", MC2_BUILD_GIT_SHA},
			{"rules", std::to_string(mc2::net::simulationRules)},
			{"family", std::to_string(mc2::net::simulationTarget)},
			{"settings", mc2::net::simSettingsText()},
			{"match", mc2::net::replayMatchText()}};
	};
	identity.directory = [] {
		if (!mc2::net::userDirectory.empty()) return mc2::net::userDirectory / "replays";
		std::array<char, 1024> root{};
		if (!gos_GetUserDataDirectory(root)) throw std::runtime_error("user folder unavailable");
		return std::filesystem::path(root.data()) / "replays";
	};
	identity.note = [](std::string_view key, std::string_view value) { crashbundle_note_vk(key, value); };
	return identity;
}
}

// Reset the per-mission sim state, reseed the RNG and clear the termination flags.
void Mission::initPrologue(MissionInitFrame& f) {
	auto& missionName = f.missionName;
	mission_phase_begin();
	script_reveal::beginMission();
	mc2::stance::clearAll();	// stances belong to the mission that set them (a save restores its own in applySaveSections)

	// SIM-SPEED-BUTTON-1: HUD-set sim speed is scoped to the mission that set
	// it — every mission starts back at the MC2_SIM_SPEED env seed (1.0 when
	// unset). Also (re)register the dev-shell get/set command (inert without
	// MC2_DEV_SHELL=1; re-registration replaces).
	simSpeedResetToSeed();
	{	// Remember game speed: env MC2_SIM_SPEED > the speed the player last chose > 1.0 (never in multiplayer)
		const auto& o = mc2::options::current();
		const float seed = mc2::sim::rememberedSeed(mc2::gate::isSet<"MC2_SIM_SPEED">(), o.rememberGameSpeed, o.lastGameSpeed, mc2::net::active());
		if (seed >= 0.f)
			simSpeedSetMultiplier(seed);
		mc2::sim::g_speedSeen = simSpeedGetMultiplier();
	}
	// FREEZE-MOVERS-1: same scoping rule as sim speed above. Re-stamps the
	// mission-frame baseline and disarms any freeze left over from a previous
	// mission, so `freeze_movers on <frame>` counts frames from THIS mission's
	// start (g_mc2FrameCounter is process-lifetime and never resets) and a
	// campaign cannot inherit a freeze nobody asked for in this mission.
	mc2FreezeMoversMissionReset();
	gos_dev_shell::registerCommand("sim_speed", devShellSimSpeed);

	// Reset GPU static-prop batcher state at every map boundary, before any
	// actor registerType() calls happen during actor spawn (Task 6).
	// M1 Task 13 (order-correct split): call order is byte-identical to original:
	//   1. GpuStaticPropBatcher::onMapLoad()   ← beginMissionEarly()
	//   2. GpuMechBatcher::onMapLoad()
	//   3. setMissionForIbl() + Registry::init() + RenderWorld::init() ← beginMissionLate()
	//   4. Mech::beginMission()
	GameAdapters::StaticProp::beginMissionEarly();         // M1 Task 13
	GpuMechBatcher::instance().onMapLoad();
	GameAdapters::StaticProp::beginMissionLate(missionName); // M1 Task 13
	GameAdapters::Mech::beginMission();              // M2: mech lifecycle

	// The mission seed: hash(missionName), overridable with MC2_RNG_SEED. The appearance stream always restarts from it
	// (a mission's decals and fall directions replay); the simulation stream (and the gosFX Stuff::Random table) too unless the
	// MC2_DETERMINISTIC_RNG=0 kill-switch is set, which restores the stock wall-clock srand.
	{
		uint32_t seed = mc2_det_rng::hashMissionName(missionName);
		const std::string seedText = mc2::gate::str<"MC2_RNG_SEED">();   // "" when unset or empty
		if (!seedText.empty())
			seed = static_cast<uint32_t>(strtoul(seedText.c_str(), nullptr, 0));
		SetSimMissionSeed(seed);   // ABL seedRandom(-1) under MC2_DETERMINISTIC_RNG reseeds from this, never the clock
		mc2_appearance_rng::reseed(seed);
		mc2_anim_rng::reseed(seed);
		ResetSimRandomDraws();
		if (mc2::gate::get<"MC2_DETERMINISTIC_RNG">()) {
			Stuff::Random::Reseed(seed);   // gosFX effect table: same mission seed, before the sim stream restarts
			gos_srand(seed);
			mc2::fmt::print_err("[DET_RNG] mission={} reseed=0x{:08X} (MC2_DETERMINISTIC_RNG=1)\n", mc2::fmt::safe(missionName ? missionName : "(null)"), mc2::fmt::as_u32(seed));
		}
        if (mc2::net::active() && (!mc2::gate::str<"MC2_COMMAND_REPLAY_PLAY">().empty() ||
            !mc2::gate::str<"MC2_COMMAND_REPLAY_RECORD">().empty()))
            mc2::net::stop("live multiplayer cannot use command replay");
        mc2::replay::setIdentity(replayIdentity());
        mc2::replay::begin(missionName, seed, mc2::gate::get<"MC2_PLAY_MISSION">() ? "mission" : "unknown-company", !mc2::net::active());
        mc2::net::beginMission(missionName, seed);
        // Logistics may already have loaded the local component table. The mission
        // must reload it from the verified match cache before any unit is spawned.
        if (mc2::net::active()) {
            mc2::net::scriptCamera = {};
            mc2::net::scriptCallout = {};
            beginMatchScriptValues();
            MasterComponent::freeMasterList();
        }
	}

	// The two-seat proof fixture compares combat and pilot steps; the end rule must not end either seat's run first.
	neverEndingStory = mc2::net::coopFixture();
	invulnerableON = false;
	mc2::match::resetLocalSwitches(mc2::net::active());
	missionLineChanged = 0;   // the steps count from 0 again: a key of the previous mission must not block the keys of this one

	terminationResult = mis_PLAYING; 


	loadProgress = 0.0f;

	loadProgress = 1.0f;
}

// Load the SP or MP team relation matrix and reset the turn counters.
void Mission::initTeamRelations(MissionLoadType loadType) {
	if ((loadType == MISSION_LOAD_SP_QUICKSTART) || (loadType == MISSION_LOAD_SP_LOGISTICS)) {
		char teamRelationsForSP[MAX_TEAMS][MAX_TEAMS] = {
			{0, 2, 1, 2, 2, 2, 2, 2},
			{2, 0, 2, 2, 2, 2, 2, 2},
			{1, 2, 0, 2, 2, 2, 2, 2},
			{2, 2, 2, 0, 2, 2, 2, 2},
			{2, 2, 2, 2, 0, 2, 2, 2},
			{2, 2, 2, 2, 2, 0, 2, 2},
			{2, 2, 2, 2, 2, 2, 0, 2},
			{2, 2, 2, 2, 2, 2, 2, 0}
		};
		for (long i = 0; i < MAX_TEAMS; i++)
			for (long j = 0; j < MAX_TEAMS; j++) {
				Team::relations[i][j] = teamRelationsForSP[i][j];
				TeamRelations[i][j] = teamRelationsForSP[i][j];
			}
		}
	else {
		char teamRelationsForMP[MAX_TEAMS][MAX_TEAMS] = {
			{0, 2, 2, 2, 2, 2, 2, 2},
			{2, 0, 2, 2, 2, 2, 2, 2},
			{2, 2, 0, 2, 2, 2, 2, 2},
			{2, 2, 2, 0, 2, 2, 2, 2},
			{2, 2, 2, 2, 0, 2, 2, 2},
			{2, 2, 2, 2, 2, 0, 2, 2},
			{2, 2, 2, 2, 2, 2, 0, 2},
			{2, 2, 2, 2, 2, 2, 2, 0}
		};
		for (long i = 0; i < MAX_TEAMS; i++)
			for (long j = 0; j < MAX_TEAMS; j++) {
				Team::relations[i][j] = teamRelationsForMP[i][j];
				TeamRelations[i][j] = teamRelationsForMP[i][j];
			}
	}
				
	turn = 0;
	mc2::render_view::resetClock();   // the previous mission's clock must not outlive its mission
	resetCombatClock();
	terminationCounterStarted = 0;
	battleResultPrinted = false;
	// A forced outcome belongs only to the mission that requested it.
	forcedTerminationResult = mis_PLAYING;
}

// Load ABL, the TGL and the mission heap.
void Mission::initCoreSystems() {
	#ifdef LAB_ONLY
	x=GetCycles();
	#endif

	initABL();

#ifdef LAB_ONLY
	x1=GetCycles();
	MCTimeABLLoad=x1-x;
#endif

	{ ZoneScopedN("Mission::init initBareMinimum"); MC2_LOAD_SCOPE("Mission::init initBareMinimum"); initBareMinimum(); }
	loadProgress = 4.0f;
	{ ZoneScopedN("Mission::init initTGLForMission"); MC2_LOAD_SCOPE("Mission::init initTGLForMission"); initTGLForMission(); }
	mission_phase_mark("setup_tgl_ready"); // LOAD-PHASE-FACTS-1
	
	
}

// Open gamesys.fit and read the weapon ranges and the general visual / sensor settings.
void Mission::initGameSystemRanges(MissionInitFrame& f) {
	auto& gameSystemFile = f.gameSystemFile; auto& result = f.result; auto& forestMoveCost = f.forestMoveCost;
	FullPathFileName fullGameSystemName;
	fullGameSystemName.init(missionPath, "gamesys", ".fit");
	
	gameSystemFile = std::make_unique<FitIniFile>();
		
	result = gameSystemFile->open(fullGameSystemName);
	MC2_VERIFY(result == NO_ERR, "Mission::init: gamesys.fit open failed (%ld): %s",
		result, static_cast<const char*>(fullGameSystemName));

	result = gameSystemFile->seekBlock("WeaponRanges");
	MC2_VERIFY(result == NO_ERR, "Mission::init: gamesys.fit missing [WeaponRanges] block");

	// The array reader succeeds on a short "f[1]" line and leaves the tail untouched: pre-set the sentinel. A band that
	// does not load goes back to the compiled-in values (mover.cpp), not the previous mission's.
	static constexpr float kBuiltIn[3][2] = {{0, 100}, {50, 150}, {100, 225}};
	float span[2];
	auto loadSpan = [&](std::string_view name, int band) {
		span[0] = span[1] = mc2::caps::kUnsetSpan;
		result = gameSystemFile->readIdFloatArray(name, span, 2);
		const bool loaded = mc2::caps::applyWeaponSpan(WeaponRanges[band], kBuiltIn[band], result == NO_ERR, span);
		MC2_VERIFY(loaded, "Mission::init: [WeaponRanges] missing or short %.*s", static_cast<int>(name.size()), name.data());
	};
	loadSpan("Short", WEAPON_RANGE_SHORT);
	loadSpan("Medium", WEAPON_RANGE_MEDIUM);
	loadSpan("Long", WEAPON_RANGE_LONG);

	// A short "f[n]" line leaves the tail untouched: clear it first so no previous mission's value stays.
	std::fill_n(OptimalRangePoints, 5, 0.0f);
	result = gameSystemFile->readIdFloatArray("OptimalRangePoints", OptimalRangePoints, 5);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [WeaponRanges] missing OptimalRangePoints");

	// Optional. Cleared first, so the last mission's never stay.
	OrderRanges[0] = OrderRanges[1] = OrderRanges[2] = 0.0f;
	gameSystemFile->readIdFloatArray("OrderRanges", OrderRanges, 3);

	// The Advanced rules' weapon ranges are not applied here: WeaponRanges stays the gamesys.fit bands, and weaponRangeWindow()
	// (code/weapon_ranges.h) lays the published per-class reach over them at every use, so a save load or another mission's rules need no re-read.

	for (long i = 0; i < 5; i++)
		for (long j = 0; j < 3; j++) {
			OptimalRangePointInRange[i][j] = false;
			if (OptimalRangePoints[i] > WeaponRanges[j][0])
				if (OptimalRangePoints[i] <= WeaponRanges[j][1])
					OptimalRangePointInRange[i][j] = true;
		}

	result = gameSystemFile->seekBlock("General");
	MC2_VERIFY(result == NO_ERR, "Mission::init: gamesys.fit missing [General] block");

	result = gameSystemFile->readIdFloat("MaxVisualRange",maxVisualRange);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [General] missing MaxVisualRange");
	MaxVisualRadius = maxVisualRange * 1.4142;

	result = gameSystemFile->readIdFloat("FireVisualRange",fireVisualRange);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [General] missing FireVisualRange");

	result = gameSystemFile->readIdULong("MaxTreeLOSBlock",MaxTreeLOSCellBlock);
	if (result != NO_ERR)
		MaxTreeLOSCellBlock = 5;

	// Same for a short line: pre-fill with the compiled-in fire ranges (mover.cpp).
	{
		static constexpr float kDefaultFireRange[NUM_FIRERANGES] = {250.0f, 500.0f, 1000.0f, 0.0f};
		std::copy_n(kDefaultFireRange, NUM_FIRERANGES, WeaponRange);
	}
	result = gameSystemFile->readIdFloatArray("WeaponRange", WeaponRange, NUM_FIRERANGES);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [General] missing WeaponRange");

	result = gameSystemFile->readIdFloat("DefaultAttackRange", DefaultAttackRange);
	if (result != NO_ERR)
		DefaultAttackRange = 75.0;

	result = gameSystemFile->readIdFloat("BaseSensorRange",baseSensorRange);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [General] missing BaseSensorRange");

	for (int i = 0; i < 256; ++i) visualRangeTable[i] = 0;
	result = gameSystemFile->readIdLongArray("VisualRangeTable",visualRangeTable,256);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [General] missing VisualRangeTable");

	result = gameSystemFile->readIdFloat("BaseHeadShotElevation",BaseHeadShotElevation);
	if (result != NO_ERR)
		BaseHeadShotElevation = 1.0f;

	result = gameSystemFile->readIdLong("ForestMoveCost", forestMoveCost);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [General] missing ForestMoveCost");

	result = gameSystemFile->readIdFloat("MaxUnitExtractDistance",MaxExtractUnitDistance);
	if (result != NO_ERR)
		MaxExtractUnitDistance = 1280.0f;	//Ten Tiles away
}

// Read the component list, the god-mode / footprint flags and the mover game-system blocks.
void Mission::initGameSystemGeneral(MissionInitFrame& f) {
	auto& gameSystemFile = f.gameSystemFile; auto& result = f.result;
	if (!MasterComponent::masterList) {
		FullPathFileName compFileName;
		compFileName.init(objectPath,"compbas",".csv");
#ifdef _DEBUG
		long loadErr = 
#endif
		    MasterComponent::loadMasterList(compFileName, 255, baseSensorRange);
		gosASSERT(loadErr == NO_ERR);

		overlayGeneratedEquipmentStatsIfEnabled();

		applyEquipmentAddFillIfEnabled(baseSensorRange);

		buildAndDumpEquipmentRegistryIfEnabled();
		dumpFireExecutorProofIfEnabled();
	}

	result = gameSystemFile->readIdUChar("GodMode", godMode);
	if (result != NO_ERR)
		godMode = 0;

	unsigned char revealTacMap;
	result = gameSystemFile->readIdUChar("RevealTacMap", revealTacMap);
	if (result != NO_ERR)
		revealTacMap = 0;
		
	result = gameSystemFile->readIdUChar("FootPrints", footPrints);
	if (result != NO_ERR)
		footPrints = 1;

	result = gameSystemFile->readIdLong("BonusTonnageDivisor",tonnageDivisor);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [General] missing BonusTonnageDivisor");

	result = gameSystemFile->readIdLong("BonusPointsPerTon",resourcesPerTonDivided);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [General] missing BonusPointsPerTon");
	
#ifndef FINAL
 	result = gameSystemFile->readIdFloat("CheatHitDamage",CheatHitDamage);
	if (result != NO_ERR)
		CheatHitDamage = 5.0f;
#endif
	
	InitDifficultySettings(gameSystemFile.get());

	result = Mover::loadGameSystem(gameSystemFile.get(), maxVisualRange);
	MC2_VERIFY(result == NO_ERR, "Mission::init: Mover::loadGameSystem failed (%ld)", result);


	result = BattleMech::loadGameSystem(gameSystemFile.get());
	MC2_VERIFY(result == NO_ERR, "Mission::init: BattleMech::loadGameSystem failed (%ld)", result);

	result = GroundVehicle::loadGameSystem(gameSystemFile.get());
	MC2_VERIFY(result == NO_ERR, "Mission::init: GroundVehicle::loadGameSystem failed (%ld)", result);

#ifdef USE_ELEMENTALS
	result = loadElementalGameSystem(gameSystemFile.get());
	gosASSERT(result == NO_ERR);
#endif
}

// Read the mine, smoke and fire settings.
void Mission::initGameSystemHazards(MissionInitFrame& f) {
	auto& gameSystemFile = f.gameSystemFile; auto& result = f.result;
	result = gameSystemFile->seekBlock("Mine");
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: gamesys.fit missing [Mine] block");

	result = gameSystemFile->readIdFloat("BaseDamage", MineDamage);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Mine] missing BaseDamage");

	result = gameSystemFile->readIdFloat("SplashDamage", MineSplashDamage);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Mine] missing SplashDamage");

	result = gameSystemFile->readIdFloat("SplashRange", MineSplashRange);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Mine] missing SplashRange");

	result = gameSystemFile->readIdLong("Explosion", MineExplosion);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Mine] missing Explosion");

	result = gameSystemFile->readIdLong("MineLayThrottle", MineLayThrottle);
	if (result != NO_ERR)
		MineLayThrottle = 50;

	result = gameSystemFile->readIdLong("MineSweepThrottle", MineSweepThrottle);
	if (result != NO_ERR)
		MineSweepThrottle = 50;

	result = gameSystemFile->readIdFloat("MineWaitTime", MineWaitTime);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Mine] missing MineWaitTime");

	result = gameSystemFile->readIdFloat("StrikeWaitTime", StrikeWaitTime);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Mine] missing StrikeWaitTime");

	result = gameSystemFile->readIdFloat("StrikeTimeToImpact", StrikeTimeToImpact);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Mine] missing StrikeTimeToImpact");

	result = gameSystemFile->seekBlock("Smoke");
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: gamesys.fit missing [Smoke] block");

	result = gameSystemFile->readIdLong("MaxSmokeSpheres",totalSmokeSpheres);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Smoke] missing MaxSmokeSpheres");

	result = gameSystemFile->readIdLong("TotalSmokeShapeSize",totalSmokeShapeSize);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Smoke] missing TotalSmokeShapeSize");

	result = gameSystemFile->seekBlock("Fire");
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: gamesys.fit missing [Fire] block");

	result = gameSystemFile->readIdLong("MaxFiresBurning", maxFiresBurning);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Fire] missing MaxFiresBurning");

	result = gameSystemFile->readIdFloat("MaxFireBurnTime", maxFireBurnTime);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Fire] missing MaxFireBurnTime");
}

// Open the mission .fit and activate the mod for it.
void Mission::initMissionFile(glm::vec3* dropZoneList, MissionInitFrame& f) {
	auto& missionName = f.missionName; auto& result = f.result; auto& missionFileName = f.missionFileName;
	missionFileName.init(missionPath,missionName,".fit");

	ActivateModForMission(missionFileName);
	// B4: one per-mission brain policy (Legacy ABL vs TechBrain), decided once the mod overlay is active.
	mc2::brainpolicy::decide(static_cast<const char*>(missionFileName), missionPath, missionName);

	duration = 60;

	f.missionFile = std::make_unique<FitIniFile>();
	missionFile = f.missionFile.get();

	result = missionFile->open(missionFileName);
	if (result != NO_ERR)
		mc2::load_abort::refuse("the mission file could not be opened");   // returns unless a load guard is open
	if (result != NO_ERR)
		STOP(("Unable to open Mission File %s",missionFileName));

	long rotate45 = 0;
	if (missionFile->seekBlock("TacMap") == NO_ERR)
		missionFile->readIdLong("Rotate45", rotate45);
	TacMap::rotate45 = (rotate45 == 1);

	if (!dropZoneList) {
		result = missionFile->seekBlock("Multiplayer");
		if (result == NO_ERR) {
		}
	}

#ifdef LAB_ONLY
	x=GetCycles();
	MCTimeMiscToTeamLoad=x-x1;
#endif
}

// Read the sky number, reset stale teams and commanders and run the cycle-test fixture.
void Mission::initSkyAndTeamReset(MissionInitFrame& f) {
	auto& result = f.result;
	//-----------------------------------
	// Find the SKY Number and save it.
	// If no number, i.e. an old mission file,
	// simply make it 1 until its written out
	// in the magical editor (tm)
	result = missionFile->seekBlock("TheSky");
	if (result != NO_ERR)
		theSkyNumber = DEFAULT_SKY;
	else
	{
		result = missionFile->readIdLong("SkyNumber",theSkyNumber);
		if (result != NO_ERR)
			theSkyNumber = DEFAULT_SKY;
			
		if ((theSkyNumber < 1) || (theSkyNumber > 21))
			theSkyNumber = DEFAULT_SKY;
	}
	{ MC2_LOAD_SCOPE("Mission::init skyPrefetch"); gos_PrefetchSkyNumber(static_cast<int>(theSkyNumber)); }   // the decode runs on the worker until missionLoaded takes it

	loadProgress = 10.0f;

	result = missionFile->seekBlock("Teams");
	Assert(result == NO_ERR, result, " Could not find Teams Block ");
	// TEAM-COMMANDER-OWNERSHIP-1: re-init guard against stale teams/commanders
	// from a prior mission that was NOT torn down (quickstart -> mission without a
	// logistics destroy). Was a duplicated inline free loop identical to the one
	// in Mission::destroy -- the divergence/dual-free source. Now the single
	// shared authority; also nulls the home aliases before they are re-pointed
	// below at :2808/:2833.
	{ MC2_LOAD_SCOPE("Mission::init resetTeamsAndCommanders"); Mission::resetTeamsAndCommanders(); }

	// MC2_MISSION_CYCLE_TEST fixture (default OFF -> stock byte-identical): the
	// real in-process proof for the class this slice retires. run_smoke launches
	// a fresh process per mission and kills it mid-play, so it never exercises an
	// in-process teardown+reload -- the exact path where the old duplicated free
	// loops used to double-free / leave home dangling. This runs a miniature
	// mission cycle of the static arrays in isolation, on EVERY mission load
	// (so it is observable inside the 30s smoke window):
	//   populate (mimics init's create loop, bumps the static counts + home) ->
	//   resetTeamsAndCommanders() (mimics destroy's free) ->
	//   resetTeamsAndCommanders() AGAIN (the ex-double-free init-then-destroy path).
	// A non-idempotent / non-null-safe helper AVs on the second free or trips the
	// verify; a helper that forgot the home aliases leaves them dangling. The
	// statics are left empty (as at entry), so the real init below is untouched.
	{
		static const bool s_missionCycleTest = mc2::gate::get<"MC2_MISSION_CYCLE_TEST">();
		if (s_missionCycleTest) {
			// State must be quiescent here (the reset above just ran).
			MC2_VERIFY(Team::numTeams == 0 && Commander::numCommanders == 0,
				"MC2_MISSION_CYCLE_TEST: entry state not clean (teams=%ld commanders=%ld)",
				Team::numTeams, Commander::numCommanders);

			// Populate a couple of slots exactly like the real create loop:
			// new Team + init(i) bumps Team::numTeams; new Commander bumps
			// Commander::numCommanders (see team.cpp:134 / comndr.cpp init()).
			for (long i = 0; i < 2 && i < MAX_TEAMS; i++) {
				Team::teams[i] = new Team;
				Team::teams[i]->init(i);
			}
			for (long i = 0; i < 2 && i < MAX_COMMANDERS; i++) {
				Commander::commanders[i] = new Commander;
				Commander::commanders[i]->setId(i);
			}
			Team::home = Team::teams[0];
			Commander::home = Commander::commanders[0];
			MC2_VERIFY(Team::numTeams == 2 && Commander::numCommanders == 2 &&
					Team::home != nullptr && Commander::home != nullptr,
				"MC2_MISSION_CYCLE_TEST: synthetic populate wrong "
				"(teams=%ld commanders=%ld)", Team::numTeams, Commander::numCommanders);

			// First reset = the "destroy frees" leg.
			Mission::resetTeamsAndCommanders();
			// Second reset back-to-back = the ex-double-free (init frees, then
			// destroy frees again). MUST be a clean no-op with home NULL.
			Mission::resetTeamsAndCommanders();
			MC2_VERIFY(Team::numTeams == 0 && Commander::numCommanders == 0 &&
					Team::home == nullptr && Commander::home == nullptr &&
					Team::teams[0] == nullptr && Commander::commanders[0] == nullptr,
				"MC2_MISSION_CYCLE_TEST: reset not idempotent / home not nulled "
				"(teams=%ld commanders=%ld home=%p/%p slot0=%p/%p)",
				Team::numTeams, Commander::numCommanders,
				static_cast<void*>(Team::home), static_cast<void*>(Commander::home),
				static_cast<void*>(Team::teams[0]), static_cast<void*>(Commander::commanders[0]));
		}
	}
}

// Create the teams and commanders from the mission file or the multiplayer setup.
void Mission::initTeamsAndCommanders(MissionLoadType loadType, glm::vec3* dropZoneList, char (*commandersToLoad)[3], MissionInitFrame& f) {
	auto& missionName = f.missionName; auto& result = f.result; auto& maxTeamID = f.maxTeamID;
	auto& maxCommanderID = f.maxCommanderID;
	maxTeamID = -1;
	maxCommanderID = -1;
	std::uint32_t partCommanderMask = 0;   // bit n: a part names commander n
	if (loadType == MISSION_LOAD_MP_LOGISTICS) {
		for (long i = 0; i < MAX_MC_PLAYERS; i++) {
			if (MPlayer->playerInfo[i].team > maxTeamID)
				maxTeamID = MPlayer->playerInfo[i].team;
			if (MPlayer->playerInfo[i].commanderID > maxCommanderID)
				maxCommanderID = MPlayer->playerInfo[i].commanderID;
		}
		}
	else {
		result = missionFile->seekBlock("Parts");
		// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1)
		MC2_VERIFY(result == NO_ERR, "Mission::init: no [Parts] block in mission .fit: %s",
			missionName ? missionName : "(null)");
		result = missionFile->readIdULong("NumParts",numParts);
		// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1)
		if (!MC2_VERIFY(result == NO_ERR, "Mission::init: [Parts] NumParts read failed"))
		{
			mc2::content::error(mc2::content::Kind::MissionData, missionFileName, "missing NumParts; no parts loaded");
			numParts = 0;
		}
		// A file-supplied count must not loop billions of failed seeks or overflow partName.
		numParts = mc2::content::limit<unsigned long>(numParts, 0, 4096, mc2::content::Kind::MissionData, missionFileName, "NumParts");
		if (numParts)
			for (int i = 1; i < static_cast<long>(numParts + 1); i++) {
				char partName[12];
				mc2::fmt::to_buf(partName, "Part{:d}", mc2::fmt::as_i32(i));

				result = missionFile->seekBlock(partName);
				// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1)
				if (!MC2_VERIFY(result == NO_ERR, "Mission::init: missing [%s] block", partName))
				{
					mc2::content::error(mc2::content::Kind::MissionData, missionFileName, partName);
					continue;
				}

				char teamID = -1;
				result = missionFile->readIdChar("TeamId", teamID);
				// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1)
				MC2_VERIFY(result == NO_ERR, "Mission::init: [%s] missing TeamId", partName);

				char commanderID = -1;
				result = missionFile->readIdChar("CommanderId", commanderID);
				if (result != NO_ERR) {
					long cID = 0;
					result = missionFile->readIdLong("CommanderId", cID);
					// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1)
					MC2_VERIFY(result == NO_ERR, "Mission::init: [%s] missing CommanderId", partName);
					const long boundedCID = mission_commander_team::boundPartId(cID, MAX_COMMANDERS);
					MC2_VERIFY(cID == boundedCID,
							"Mission::init: [%s] CommanderId %ld outside [-1, MAX_COMMANDERS) -- bounding",
							partName, cID);
					commanderID = static_cast<char>(boundedCID);
				}

				if (MPlayer && dropZoneList) {
					//-------------------------------------------------------------
					// Since dropZoneList is not NULL, we know this was not started
					// from the command-line...
					long origCommanderID = commanderID;
					if (origCommanderID >= 0 && origCommanderID < MAX_COMMANDERS) {
						commanderID = commandersToLoad[origCommanderID][0];
						teamID = commandersToLoad[origCommanderID][1];
					}
				}

				// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1):
				// file-supplied TeamId/CommanderId (chars, up to 127) feed
				// maxTeamID/maxCommanderID unchecked; ids > 7 overflow the
				// static Team::teams[MAX_TEAMS]/Commander::commanders[
				// MAX_COMMANDERS] init-loop WRITES below (adversarial A5, the
				// SP-reachable landmine). Verify at the read site + bound.
				const long boundedTeam = mission_commander_team::boundPartId(teamID, MAX_TEAMS);
				MC2_VERIFY(static_cast<long>(teamID) == boundedTeam,
						"Mission::init: [%s] TeamId %d outside [-1, MAX_TEAMS) -- bounding",
						partName, static_cast<int>(teamID));
				teamID = static_cast<char>(boundedTeam);
				const long boundedCommander = mission_commander_team::boundPartId(commanderID, MAX_COMMANDERS);
				MC2_VERIFY(static_cast<long>(commanderID) == boundedCommander,
						"Mission::init: [%s] CommanderId %d outside [-1, MAX_COMMANDERS) -- bounding",
						partName, static_cast<int>(commanderID));
				commanderID = static_cast<char>(boundedCommander);

				mission_commander_team::notePartTeam(f.commanderPartTeam, commanderID, teamID);
				if (commanderID >= 0) partCommanderMask |= 1u << commanderID;
				maxCommanderID = std::max<long>(maxCommanderID, commanderID);
				maxTeamID = std::max<long>(maxTeamID, teamID);
			}
	}

	//----------------------------------------------
	// Now, init the teams and commanders we need...
	// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1):
	// write-side guard for the marquee static-array overflow -- covers ALL
	// sources of maxTeamID/maxCommanderID (file parts above, MP_LOGISTICS
	// playerInfo branch), not just the SP read site.
	if (!MC2_VERIFY(maxTeamID < MAX_TEAMS,
			"Mission::init: maxTeamID %ld >= MAX_TEAMS %d -- bounding (Team::teams[] write overflow)",
			maxTeamID, MAX_TEAMS))
		maxTeamID = MAX_TEAMS - 1;
	if (!MC2_VERIFY(maxCommanderID < MAX_COMMANDERS,
			"Mission::init: maxCommanderID %ld >= MAX_COMMANDERS %d -- bounding (Commander::commanders[] write overflow)",
			maxCommanderID, MAX_COMMANDERS))
		maxCommanderID = MAX_COMMANDERS - 1;
	// Decide "no parts" before the raise below; the raise only protects the arrays.
	const bool missionHasNoParts = (maxTeamID < 0) || (maxCommanderID < 0);
	maxTeamID = std::max<long>(maxTeamID, 0);
	maxCommanderID = std::max<long>(maxCommanderID, 0);
	if (!missionHasNoParts) mc2::net::agreeSeats(partCommanderMask);
	for (int i = 0; i <= maxTeamID; i++) {
		Team::teams[i] = new Team;
		Team::teams[i]->init(i);
	}
	// maxCommanderID stays the authored limit: commandersToLoad is read with it.
	const int lastCreatedCommander = mc2::owner::lastCommander(static_cast<int>(maxCommanderID), mc2::owner::matchSeats());
	for (int i = 0; i <= lastCreatedCommander; i++) {
		Commander::commanders[i] = new Commander;
		Commander::commanders[i]->setId(i);
	}
	
	if (MPlayer) {
		Team::home = Team::teams[MultiPlayTeamId];
		Commander::home = Commander::commanders[MultiPlayCommanderId];
		for (long i = 0; i <= maxCommanderID; i++)
			if (MPlayer->playerInfo[i].commanderID > -1)
				Commander::commanders[MPlayer->playerInfo[i].commanderID]->setTeam(Team::teams[MPlayer->playerInfo[i].team]);
		}
	else {
		// CRASH-HARDEN (MISSION-NO-COMMANDERS): a mission .fit with no [Parts]
		// (or no part carrying TeamId/CommanderId) leaves maxTeamID/
		// maxCommanderID at -1, so the init loops above create NO teams and NO
		// commanders — teams[0]/commanders[0] stay NULL and the setTeam calls
		// below AV (0xC0000005 null read). The seekBlock("Parts") gosASSERTs
		// upstream are no-ops in RelWithDebInfo, so this is reachable with any
		// hand-made/imported map (e.g. terrain-gen imports that only wrote
		// [ColorMap]/[Terrain]). Fail with a clear fatal instead of the AV.
		// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1):
		// aligned with the existing CRASH-HARDEN STOP (b71702ba) below -- in
		// fatal mode the verify stops first with the same message; in log/off
		// mode the legacy STOP path is preserved unchanged.
		MC2_VERIFY(!missionHasNoParts && (Team::teams[0] != nullptr) && (Commander::commanders[0] != nullptr),
			"mission has no commanders -- invalid mission data (no [Parts] with TeamId/CommanderId): %s",
			missionName ? missionName : "(null)");
		if (missionHasNoParts || (Team::teams[0] == nullptr) || (Commander::commanders[0] == nullptr))
			STOP(("mission has no commanders -- invalid mission data (no [Parts] with TeamId/CommanderId): %s",
			      missionName ? missionName : "(null)"));
		Team::home = Team::teams[0];
		Commander::home = Commander::commanders[0];
		for (long i = 0; i <= maxCommanderID; i++) {
			// MC2_VERIFY reclassified from gosASSERT (slice MC2-VERIFY-LIVE-1):
			// caller-supplied commandersToLoad[8][3] is read up to
			// maxCommanderID (now bounded above) and its commander/team ids
			// index the static arrays -- verify both ids + that the referenced
			// slots were actually created before the setTeam deref
			// (adversarial A5: the :2744 read-overflow companion).
			long ctlCommander = commandersToLoad[i][0];
			long ctlTeam = commandersToLoad[i][1];
			if (ctlCommander > -1) {
				if (mission_commander_team::unusedIdentity(f.commanderPartTeam, ctlCommander, ctlTeam, i) &&
					Commander::commanders[ctlCommander] != nullptr) {
					Commander::commanders[ctlCommander]->setTeam(Team::home);
					continue;
				}
				if (!MC2_VERIFY_BOUNDS(ctlCommander, MAX_COMMANDERS, "Mission::init commandersToLoad commander") ||
					!MC2_VERIFY_BOUNDS(ctlTeam, MAX_TEAMS, "Mission::init commandersToLoad team") ||
					!MC2_VERIFY((Commander::commanders[ctlCommander] != nullptr) && (Team::teams[ctlTeam] != nullptr),
						"Mission::init: commandersToLoad[%ld] names uninitialized commander %ld / team %ld",
						i, ctlCommander, ctlTeam))
				{
					// The logistics table is identity {i,i,i}, so a mission whose commander i has
					// no team i (e.g. MCO: CommanderId 2 / TeamId 0 ally parts, two teams) lands
					// here. That is valid data: use the team the commander's own parts declare.
					// Only a commander with no usable parts team is a content error.
					const bool ctlCmdOk = (ctlCommander > -1) && (ctlCommander < MAX_COMMANDERS) &&
						(Commander::commanders[ctlCommander] != nullptr);
					const long partTeam = mission_commander_team::resolvePartTeam(f.commanderPartTeam, ctlCommander, ctlCmdOk, MAX_TEAMS,
						[](long t) { return Team::teams[t] != nullptr; });
					if (partTeam > -1) {
						if (mc2_diag::tagRequested("COMMANDER_TEAM"))
							mc2::fmt::print_out("[COMMANDER_TEAM v1] commander={:d} logistics_team={:d} part_team={:d}\n", mc2::fmt::as_i32(ctlCommander),
								mc2::fmt::as_i32(ctlTeam), mc2::fmt::as_i32(partTeam));
						if (Commander::commanders[ctlCommander]->getTeam() == nullptr)
							Commander::commanders[ctlCommander]->setTeam(Team::teams[partTeam]);
						continue;
					}
					mc2::content::error(mc2::content::Kind::MissionData, missionFileName,
						"commandersToLoad entry has no usable team and the commander has no part naming one; falling back to home team");
					// mc10 load crash: the logistics table is identity {i,i,i}, so
					// a mission with fewer teams than commanders named a null team
					// and left the commander team-less; later code dereferences
					// Commander::team. Fall back to the home team (as quickstart's
					// {2,0,2} table does) so no commander is left without a team.
					if ((ctlCommander > -1) && (ctlCommander < MAX_COMMANDERS) &&
						(Commander::commanders[ctlCommander] != nullptr) && (Commander::commanders[ctlCommander]->getTeam() == nullptr))
						Commander::commanders[ctlCommander]->setTeam(Team::home);
					continue;
				}
				Commander::commanders[ctlCommander]->setTeam(Team::teams[ctlTeam]);
			}
		}
		Commander::commanders[0]->setTeam(Team::home);
		// An id above the authored limit never passes the loop above, and a guest id in a gap must not depend on unusedIdentity.
		for (int i = 0; i <= lastCreatedCommander; i++)
			if (mc2::owner::addedForCoop(i, static_cast<int>(maxCommanderID), mc2::owner::matchSeats()))
				Commander::commanders[i]->setTeam(Team::teams[0]);
	}
}

// Create the trigger-area and sensor managers and read the drop zone.
void Mission::initTriggerAndDropZone(MissionInitFrame& f) {
	auto& result = f.result;
	if (Mover::triggerAreaMgr) {
		delete Mover::triggerAreaMgr;
		Mover::triggerAreaMgr = nullptr;
	}
	Mover::triggerAreaMgr = new TriggerAreaManager;
	Assert(Mover::triggerAreaMgr != nullptr, 0, " Mossion.init: unable to init triggerAreaMgr ");

	SensorManager = std::make_unique<SensorSystemManager>();
	Assert(SensorManager != nullptr, 0, " Unable to init sensor system manager ");
	result = SensorManager->init(true);
	Assert(result == NO_ERR, result, " could not start Sensor System Manager ");

	result = missionFile->seekBlock( "DropZone0" );
	if ( result == NO_ERR ) // lets not enforce drop zones for now
	{
		missionFile->readIdFloat( "PositionX", dropZone.x );
		missionFile->readIdFloat( "PositionY", dropZone.y );
	}
	else
	{
		dropZone.x = -1.f;
		dropZone.y = -1.f;
	}

#ifdef LAB_ONLY
	x1=GetCycles();
	MCTimeTeamLoad=x1-x;
#endif
}

// Read the mission settings, create the object manager.
void Mission::initMissionSettings(MissionInitFrame& f) {
	auto& result = f.result;
	result = missionFile->seekBlock("MissionSettings");
	MC2_VERIFY(result == NO_ERR, "Mission::init: mission .fit missing [MissionSettings] block");
	// Without the block the resource points below stay unset: nothing playable follows. Nothing of the campaign is touched before this line.
	if (result != NO_ERR)
		mc2::load_abort::refuse("the mission file has no [MissionSettings] block");

	result = missionFile->readIdUChar("scenarioTuneNum",missionTuneNum);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [MissionSettings] missing scenarioTuneNum");

	long numRPoints;
	result = missionFile->readIdLong("ResourcePoints",numRPoints);
	if (MaxResourcePoints > -1 && mc2::net::active())
		mc2::fmt::print_err("[MP_START v1] -rps is ignored in a match; the mission's own resource points count\n");
	numRPoints = mc2::match::resourcePointsFor(numRPoints, MaxResourcePoints, mc2::net::active());
	if (MPlayer) {
		numRPoints = MPlayer->missionSettings.resourcePoints;
		for (auto & playerInfoElem : MPlayer->playerInfo) {
			playerInfoElem.resourcePoints = MPlayer->missionSettings.resourcePoints;
			playerInfoElem.resourcePointsGained = 0;
			playerInfoElem.resourcePointsAtStart = MPlayer->missionSettings.resourcePoints;
		}
	}
	LogisticsData::instance->setResourcePoints(numRPoints);
	LogisticsData::instance->strikes.load([&](const char* key, long& n) { return !MPlayer && missionFile->readIdLong(key, n) == NO_ERR; });
	LogisticsData::instance->scriptMoney.held = 0;
	LogisticsData::instance->rpLedger.discard();   // the mission restored its RP: an unsettled in-mission exchange (abort/loss/retry) is void
	if (!MPlayer)
		LogisticsData::instance->markPurchaseFilesAtMissionStart();   // 1196: a skipped lost mission takes back the technology it unlocked

	if (MPlayer) {
		result = missionFile->readIdULong("NumRandomRPbuildings", MPlayer->numRandomResourceBuildings);
		if (result == NO_ERR)
			MPlayer->numRandomResourceBuildings = mc2::content::limit<unsigned long>(MPlayer->numRandomResourceBuildings, 0, 4096, mc2::content::Kind::MissionData, missionFile->getFilename(), "NumRandomRPbuildings");
	}

	{ ZoneScopedN("Mission::init Footprints"); Footprints::init(); }

	ObjectManager = new GameObjectManager;
	if (!ObjectManager)
		Fatal(0, " Mission.init: unable to create ObjectManager ");
	{ ZoneScopedN("Mission::init ObjectManager"); ObjectManager->init("object2", 716799, 3072000); }
	gosASSERT(result == NO_ERR);

	
	{ ZoneScopedN("Mission::init CollisionSystem"); ObjectManager->initCollisionSystem(missionFile); }
}

// Open the terrain pak and load, prime and size the terrain.
void Mission::initTerrain(MissionInitFrame& f) {
	auto& missionName = f.missionName; auto& result = f.result; auto& pakFile = f.pakFile;
	FullPathFileName terrainFileName;
	terrainFileName.init( missionPath, missionName, ".pak" ); 

	result = pakFile.open( terrainFileName );
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1):
	// the terrain .pak is a required per-mission data file; a failed open feeds a
	// closed PacketFile into terrain load below (garbage/empty terrain).
	MC2_VERIFY( result == NO_ERR, "Mission::init: terrain .pak open failed (%ld): %s",
		result, static_cast<const char*>(terrainFileName) );

	land = new Terrain;

	land->getColorMapName(missionFile);

	gosASSERT(land != nullptr);

	loadProgress = 15.0f;

#ifdef LAB_ONLY
	x=GetCycles();
	MCTimeObjectLoad=x-x1;
#endif

	long terrainInitResult;
	mission_phase_mark("mission_settings_ready");
	{
		ZoneScopedN("Mission::init land->init"); MC2_LOAD_SCOPE("Mission::init land->init");
		terrainInitResult = land->init(&pakFile, 0, GameVisibleVertices, loadProgress, 20.0 );
	}
	mission_phase_mark("terrain_data_ready");

	if (terrainInitResult != NO_ERR)
	{
		STOP(("Could not load terrain.  Probably size was wrong!"));
	}

	loadProgress = 35.0f;

#ifdef LAB_ONLY
	x1=GetCycles();
	MCTimeTerrainLoad=x1-x;
#endif

	{ ZoneScopedN("Mission::init land->load"); MC2_LOAD_SCOPE("Mission::init land->load"); land->load( missionFile ); }
	mission_phase_mark("terrain_config_ready");

	loadProgress = 36.0f;
	{ ZoneScopedN("Mission::init land->primeMissionTerrainCache"); MC2_LOAD_SCOPE("Mission::init land->primeMissionTerrainCache"); land->primeMissionTerrainCache(loadProgress, 4.0f); }
	loadProgress = 40.0f;
	mission_phase_mark("terrain_ready"); // LOAD-PHASE-FACTS-1: FST/pak parse + terrain prime done
}

void Mission::configurePathfinding(long forestMoveCost) {
	PathFindMap[SECTOR_PATHMAP]->blockedDoorCallback = GetBlockedDoorCells;
	PathFindMap[SECTOR_PATHMAP]->placeStationaryMoversCallback = PlaceStationaryMovers;
	PathFindMap[SIMPLE_PATHMAP]->placeStationaryMoversCallback = PlaceStationaryMovers;
	PathFindMap[SECTOR_PATHMAP]->forestCost = forestMoveCost;
	PathFindMap[SIMPLE_PATHMAP]->forestCost = forestMoveCost;
	MOVE_configurePathFindMaps();
	PathManager = new MovePathManager;
}

// Initialise the move system, the path-find maps and the path manager.
void Mission::initPathfinding(MissionInitFrame& f) {
	auto& forestMoveCost = f.forestMoveCost; auto& pakFile = f.pakFile;
	Assert(SimpleMovePathRange > 20, SimpleMovePathRange, " Simple MovePath Range too small ");
	MOVE_init(SimpleMovePathRange);
	if (pakFile.seekPacket(4) == NO_ERR)
	{
		if (pakFile.getPacketSize() != 0)
		{
			MOVE_readData(&pakFile, 4);
			if (!GameMap) {
				mc2::content::error(mc2::content::Kind::MissionData, pakFile.getFilename(), "mission move map is cut short or of impossible size; replaced by a blank passable map");
			} else if (GlobalMoveMap[0]->badLoad) {
				PAUSE((" Mission.init: bad/old move data — skipping gate callback wiring; pathfinding degraded "));
				GameMap->placeMoversCallback = PlaceMovers;
			} else {
				GameMap->placeMoversCallback = PlaceMovers;
				GlobalMoveMap[0]->isGateDisabledCallback = IsGateDisabled;
				GlobalMoveMap[1]->isGateDisabledCallback = IsGateDisabled;
				GlobalMoveMap[2]->isGateDisabledCallback = IsGateDisabled;
				GlobalMoveMap[0]->isGateOpenCallback = IsGateOpen;
				GlobalMoveMap[1]->isGateOpenCallback = IsGateOpen;
				GlobalMoveMap[2]->isGateOpenCallback = IsGateOpen;
			}
		}
		else {
			// Packet 4 is empty — mission was saved without MOVE data.
			STOP(("Mission has not movement Data.  QuickSaved Map?"));
		}
	}

	// Safety net: if GameMap is still NULL here the mission will crash in
	// goal.cpp, group.cpp, etc. at frame ~1455 when the AI starts calculating
	// paths (GameMap->width/height accessed without null guard everywhere).
	// Covers three failure modes:
	//   (a) seekPacket(4) returned error — no packet 4 at all
	//   (b) getPacketSize() == 0 — packet reserved but empty
	//   (c) badLoad on GlobalMoveMap[0] left GameMap initialised but
	//       GlobalMoveMap[1/2] == NULL (hover/heli units crash if ever used)
	// Build a blank all-passable MOVE from terrain dimensions.
	// Round moveSide DOWN to the nearest SECTOR_DIM multiple so
	// GlobalMap::build's assertion passes on non-standard map sizes.
	if (!GameMap) {
		int cellSide = Terrain::realVerticesMapSide - 1;
		const int terrainCells = cellSide * MAPCELL_DIM;
		// Size the grid from the terrain, clamp to the engine cap FIRST, then round down to a
		// SECTOR_DIM multiple (rounding before the clamp left a 1024 side, which is not one).
		int moveSide = terrainCells;
		moveSide = std::min<int>(moveSide, MAX_MAP_CELL_WIDTH);
		if (moveSide % SECTOR_DIM != 0)
			moveSide = (moveSide / SECTOR_DIM) * SECTOR_DIM;  // round down
		if (moveSide > 0) {
			mc2::fmt::print_out("[MISSION] synthesizing blank MOVE: moveSide={:d} terrainCells={:d} cap={:d} (terrainVtx={:d})\n", mc2::fmt::as_i32(moveSide), mc2::fmt::as_i32(terrainCells), mc2::fmt::as_i32(MAX_MAP_CELL_WIDTH), mc2::fmt::as_i32(static_cast<int>(Terrain::realVerticesMapSide)));
			if (terrainCells > moveSide)
				mc2::fmt::print_out("[MISSION] WARNING: terrain is {:d} cells/side but the MOVE grid is capped at {:d}; cells beyond row/col {:d} (top-left anchored) have no pathing\n", mc2::fmt::as_i32(terrainCells), mc2::fmt::as_i32(moveSide), mc2::fmt::as_i32(moveSide));
			fflush(stdout);
			MOVE_buildData(moveSide, moveSide, nullptr /*all-passable blank*/, 0, nullptr);
			if (GameMap) {
				GameMap->placeMoversCallback = PlaceMovers;
				for (auto & GlobalMoveMapElem : GlobalMoveMap) {
					GlobalMoveMapElem->isGateDisabledCallback = IsGateDisabled;
					GlobalMoveMapElem->isGateOpenCallback = IsGateOpen;
				}
			}
		}
	}

	if (land) land->reloadVisualHeightWithPassability(GameMap);
	configurePathfinding(forestMoveCost);

#ifdef LAB_ONLY
	x=GetCycles();
	MCTimeMoveLoad=x-x1;
#endif
}

// Mount the ABL core libraries.
void Mission::initAblCoreLibs(MissionInitFrame& f) {
	auto& numErrors = f.numErrors; auto& numLinesProcessed = f.numLinesProcessed;
	numErrors = 0, numLinesProcessed = 0;
	// ABL-CORE-LIBRARY-MOUNT-1: declarative core-library table (replaces three hardcoded
	// gosASSERT'd loads). orders/miscfunc are universal; corebrain (MCO / wolfman-MC2X) and
	// mc2xcore (cveg / MC2X-R52) are the two core-brain variants — load whichever a mod
	// provides, so MC2X- and MCO-lineage mod missions (e.g. DarkRain "torrin") get their core
	// brain orders + eternals (corePatrol/coreGuard/coreRepair/noAttackCode/wxmCode/…) defined.
	// Absent optional cores are a clean no-op (stock/MCO ship no mc2xcore.abx). Our Enhanced
	// brain (MC2_BRAIN_*) layers on top via the _ai.fit/_specials.fit loader below — this only
	// provides the native ABL base. Soft-fail (log, no crash) so a missing lib degrades rather
	// than asserting. Trace with MC2_ABL_CORE_TRACE=1.
	static const struct AblCoreLib { const char* name; bool required; } kAblCoreLibs[] = {
		{ "orders",    true  },
		{ "miscfunc",  true  },
		{ "corebrain", false },   // MCO / wolfman-MC2X core
		{ "mc2xcore",  false },   // cveg / MC2X-R52 core
	};
	const bool ablCoreTrace = false;
	for (const AblCoreLib& lib : kAblCoreLibs) {
		FullPathFileName libPath;
		libPath.init(missionPath, lib.name, ".abx");
		if (!fileExists(libPath, FILE_ON_DISK | FILE_ON_FST)) {
			if (lib.required) {
				mc2::content::error(mc2::content::Kind::MissionData, static_cast<const char*>(libPath), "required ABL library missing");
				mc2::fmt::print_err("[ABL_CORE] WARN: required library {}.abx not found at {}\n", mc2::fmt::safe(lib.name), mc2::fmt::safe(missionPath));
			} else if (ablCoreTrace)
				mc2::fmt::print_err("[ABL_CORE] optional library {}.abx absent — skipped\n", mc2::fmt::safe(lib.name));
			continue;
		}
		numErrors = 0;
		ABLModulePtr library = ABLi_loadLibrary(libPath, &numErrors, &numLinesProcessed);
		if (lib.required && (!library || numErrors))
			mc2::content::error(mc2::content::Kind::MissionData, static_cast<const char*>(libPath), "required ABL library failed to load");
		if (ablCoreTrace)
			mc2::fmt::print_err("[ABL_CORE] load {}.abx -> {} (errors={:d})\n", mc2::fmt::safe(lib.name), mc2::fmt::safe(library ? "OK" : "NULL"), mc2::fmt::as_i32(numErrors));
	}
}

// Pick the mission script and build the mission brain.
void Mission::initMissionScript(MissionInitFrame& f) {
	auto& result = f.result; auto& numErrors = f.numErrors; auto& numLinesProcessed = f.numLinesProcessed;
	result = missionFile->seekBlock("Script");
	MC2_VERIFY(result == NO_ERR, "Mission::init: mission .fit missing [Script] block");

	result = missionFile->readIdString("ScenarioScript",missionScriptName,79);
	MC2_VERIFY(result == NO_ERR, "Mission::init: [Script] missing ScenarioScript");

	// Converted missions retain their ABL objectives and events under LegacyScenarioScript.
	if (missionScriptName[0] == '\0') {
		char legacyScriptName[80] = {0};
		if (missionFile->readIdString("LegacyScenarioScript", legacyScriptName, 79) == NO_ERR &&
		    legacyScriptName[0] != '\0') {
			strncpy(missionScriptName, legacyScriptName, 79);
			missionScriptName[79] = '\0';
			mc2::fmt::print_err("[MISSIONFIT_OPORD] empty ScenarioScript -> LegacyScenarioScript '{}'\n", mc2::fmt::safe(missionScriptName));
		}
	}

	// Explicit terrain materials take precedence over the visual profile.
	visualTuning_applyProfile(missionScriptName);
	terrainMaterials_apply(missionScriptName);

	FullPathFileName brainFileName;
	brainFileName.init(missionPath, missionScriptName, ".abl");
	
	missionScriptHandle = ABLi_preProcess(brainFileName, &numErrors, &numLinesProcessed);
	if (missionScriptHandle < 0 || numErrors != 0) mc2::content::error(mc2::content::Kind::MissionData, static_cast<const char*>(brainFileName), missionScriptHandle < 0 ? "mission ABL failed to load" : "mission ABL compiled with errors");
	if (missionScriptHandle < 0) {
		missionBrain = nullptr;
		missionBrainParams = nullptr;
		missionBrainCallback = nullptr;
		return;
	}
	
	missionBrain = new ABLModule;
	gosASSERT(missionBrain != nullptr);
		
#ifdef _DEBUG
	long brainErr = 
#endif
		missionBrain->init(missionScriptHandle);
	gosASSERT(brainErr == NO_ERR);

	missionBrain->setName("Mission");

	missionBrainParams = new ABLParam;
	gosASSERT(missionBrainParams != nullptr);

	missionBrainCallback = missionBrain->findFunction("handlemessage", TRUE);

#ifdef LAB_ONLY
	x1=GetCycles();
	MCTimeMissionABLLoad=x1-x;
#endif
}
extern void preloadMissionSupportAtLoad();
// Mission load sequence. Each phase is a member helper declared in mission.h, run in the original order; the
// shared locals live in MissionInitFrame. The Tracy zone and the missionFileName char-array reset stay here.
void Mission::init (mc2::czstring missionName, MissionLoadType loadType, long dropZoneID, glm::vec3* dropZoneList, char commandersToLoad[8][3], long numMoversPerCommander)
{
	const graphics::HangLoadScope missionLoad;
	struct SimulationPhase {
		bool previous = simPresentationPass;
		SimulationPhase() { simPresentationPass = false; }
		~SimulationPhase() { simPresentationPass = previous; }
	} simulationPhase;
	extern int g_lightProbeSetupPath; g_lightProbeSetupPath = 1; // [GPUPROPS v1]
	ZoneScopedN("Mission::init"); MC2_LOAD_SCOPE("Mission::init");
	mc2airfield::setMission(missionName);   // MC2_AIRFIELD_WORN: drawing only
	MissionInitFrame f;
	// The frame owns the mission file; a load that ends by exception must not leave the member pointing at it.
	struct DropMissionFile {
		FitIniFilePtr& file;
		~DropMissionFile() { if (std::uncaught_exceptions()) file = nullptr; }
	} dropMissionFile{missionFile};
	mc2::stops::reset();
	mc2::content::resetMission();
	mc2::mission_scope::begin();
	if (LogisticsData::instance) LogisticsData::instance->publishRules(); // immutable game-rules snapshot for this mission (code/game_rules.h)
	if (loadType == MISSION_LOAD_SP_QUICKSTART &&
		(!LogisticsData::instance || !LogisticsData::instance->hasCampaignRules())) {
		// A direct start has no campaign: stock rules, the mods' rule defaults, the player's explicit options.cfg keys (code/prefs_io.cpp).
		mc2::rules::publishDirectStartRules(MPlayer || mc2::net::active());
	}
	f.missionFileView = &missionFile;
	f.missionName = missionName;
	resetOrderIngress(); // Old tokens cannot cross reinitialization.
	{ ZoneScopedN("init.initPrologue"); MC2_LOAD_SCOPE("init.initPrologue"); initPrologue(f); }
	{ ZoneScopedN("init.initTeamRelations"); MC2_LOAD_SCOPE("init.initTeamRelations"); initTeamRelations(loadType); }
	{ ZoneScopedN("init.initCoreSystems"); MC2_LOAD_SCOPE("init.initCoreSystems"); initCoreSystems(); }
	graphics::pump_loading_events();
	{ ZoneScopedN("init.initGameSystemRanges"); MC2_LOAD_SCOPE("init.initGameSystemRanges"); initGameSystemRanges(f); }
	{ ZoneScopedN("init.initGameSystemGeneral"); MC2_LOAD_SCOPE("init.initGameSystemGeneral"); initGameSystemGeneral(f); }
	{ ZoneScopedN("init.initGameSystemHazards"); MC2_LOAD_SCOPE("init.initGameSystemHazards"); initGameSystemHazards(f); }
	memset(missionFileName,0,80);
	strncpy(missionFileName,missionName,79);
	{ ZoneScopedN("init.initMissionFile"); MC2_LOAD_SCOPE("init.initMissionFile"); initMissionFile(dropZoneList, f); }
	{ ZoneScopedN("init.initSkyAndTeamReset"); MC2_LOAD_SCOPE("init.initSkyAndTeamReset"); initSkyAndTeamReset(f); }
	{ ZoneScopedN("init.initTeamsAndCommanders"); MC2_LOAD_SCOPE("init.initTeamsAndCommanders"); initTeamsAndCommanders(loadType, dropZoneList, commandersToLoad, f); }
	{ ZoneScopedN("init.initTriggerAndDropZone"); MC2_LOAD_SCOPE("init.initTriggerAndDropZone"); initTriggerAndDropZone(f); }
	{ ZoneScopedN("init.initMissionSettings"); MC2_LOAD_SCOPE("init.initMissionSettings"); initMissionSettings(f); }
	graphics::pump_loading_events();
	// The mech chassis, components and variant tables the first mech needs: stepped in the terrain steps' waits instead of at the first mech.
	if (LogisticsData::instance) LogisticsData::instance->prepareMechBayData();
	{ ZoneScopedN("init.initTerrain"); MC2_LOAD_SCOPE("init.initTerrain"); initTerrain(f); }
	graphics::pump_loading_events();
	{ ZoneScopedN("init.initPathfinding"); MC2_LOAD_SCOPE("init.initPathfinding"); initPathfinding(f); }
	graphics::pump_loading_events();
	{ ZoneScopedN("init.initAblCoreLibs"); MC2_LOAD_SCOPE("init.initAblCoreLibs"); initAblCoreLibs(f); }
	graphics::pump_loading_events();
	{ ZoneScopedN("init.initMissionScript"); MC2_LOAD_SCOPE("init.initMissionScript"); initMissionScript(f); }
	{ ZoneScopedN("init.initWarriorsHeader"); MC2_LOAD_SCOPE("init.initWarriorsHeader"); initWarriorsHeader(f); }
	{ ZoneScopedN("init.loadWarriors"); MC2_LOAD_SCOPE("init.loadWarriors"); loadWarriors(f); }
	graphics::pump_loading_events();
	{ ZoneScopedN("init.soakAutowinCheck"); MC2_LOAD_SCOPE("init.soakAutowinCheck"); soakAutowinCheck(f); }
	{ ZoneScopedN("init.loadBrainParamsPhase"); MC2_LOAD_SCOPE("init.loadBrainParamsPhase"); loadBrainParamsPhase(f); }
	{ ZoneScopedN("init.loadMissionFitOpord"); MC2_LOAD_SCOPE("init.loadMissionFitOpord"); loadMissionFitOpord(f); }
	{ ZoneScopedN("init.loadBrainRuntime"); MC2_LOAD_SCOPE("init.loadBrainRuntime"); loadBrainRuntime(f); }
	{ ZoneScopedN("init.loadTacticWeights"); MC2_LOAD_SCOPE("init.loadTacticWeights"); loadTacticWeights(f); }
	{ ZoneScopedN("init.loadBrainDispatch"); MC2_LOAD_SCOPE("init.loadBrainDispatch"); loadBrainDispatch(f); }
	{ ZoneScopedN("init.initPartsHeader"); MC2_LOAD_SCOPE("init.initPartsHeader"); initPartsHeader(f); }
	{ ZoneScopedN("init.initPartsLoad"); MC2_LOAD_SCOPE("init.initPartsLoad"); initPartsLoad(loadType, dropZoneID, dropZoneList, commandersToLoad, numMoversPerCommander, f); }
	graphics::pump_loading_events();
	{ ZoneScopedN("init.initObjectCounts"); MC2_LOAD_SCOPE("init.initObjectCounts"); initObjectCounts(loadType, f); }
	{ ZoneScopedN("init.preloadTickSpawnTypes"); MC2_LOAD_SCOPE("init.preloadTickSpawnTypes"); ObjectManager->preloadTickSpawnTypes(); }   // G7: the overlap worker must never load an object type
	{ ZoneScopedN("init.initGpuAndLighting"); MC2_LOAD_SCOPE("init.initGpuAndLighting"); initGpuAndLighting(); }
	{ ZoneScopedN("init.initSpawnActors"); MC2_LOAD_SCOPE("init.initSpawnActors"); initSpawnActors(loadType); }
	for (unsigned long i = 1; i <= f.numWarriors; ++i) {
		const int target = f.escortTarget[i];
		if (!target) continue;
		auto* escort = MechWarrior::warriorList[i];
		auto* pilot = MechWarrior::warriorList[target];
		if (escort && escort->getBrainRuntime() && pilot && pilot->getVehicle())
			escort->getBrainRuntime()->escortTargetWID = pilot->getVehicle()->getWatchID();
	}
	{ ZoneScopedN("init.initTerrainObjectsLoad"); MC2_LOAD_SCOPE("init.initTerrainObjectsLoad"); initTerrainObjectsLoad(commandersToLoad, f); }
	graphics::pump_loading_events();
	{ ZoneScopedN("init.initDisableAndObjectives"); MC2_LOAD_SCOPE("init.initDisableAndObjectives"); initDisableAndObjectives(f); }
	{ ZoneScopedN("init.initCommanders"); MC2_LOAD_SCOPE("init.initCommanders"); initCommanders(commandersToLoad, f); }
	{ ZoneScopedN("init.bindOrderRecipients"); MC2_LOAD_SCOPE("init.bindOrderRecipients"); bindOrderRecipients(); } // Commander groups finalize the actors' runtime roster IDs.
	{ ZoneScopedN("init.admitAuthoredRoutes"); MC2_LOAD_SCOPE("init.admitAuthoredRoutes"); admitAuthoredRoutes(); }
	{ ZoneScopedN("init.initWeatherCamera"); MC2_LOAD_SCOPE("init.initWeatherCamera"); initWeatherCamera(f); }
	{ ZoneScopedN("init.initInterface"); MC2_LOAD_SCOPE("init.initInterface"); initInterface(f); }
	{ ZoneScopedN("init.topUpCoopRoster"); MC2_LOAD_SCOPE("init.topUpCoopRoster"); topUpCoopRoster(); }
	// Network match: every object but trees (never picked nor targeted) gets its watch ID now, in manager order, so the interface (mouse pick, click) never assigns one on one PC only.
	// Solo play assigns nothing; the tag only reports how many numbers would stay free.
	if (mc2::net::active() || mc2_diag::tagRequested("WATCHID_FREE")) {
		ZoneScopedN("init.assignAllWatchIDs");
		const bool net = mc2::net::active();
		const long freeIds = ObjectManager->assignAllWatchIDs(net);
		mc2::fmt::print_err("[WATCHID_FREE v1] mission={} net={} free={} cap={}\n", mc2::fmt::safe(missionName), net ? 1 : 0, freeIds, ObjectManager->getMaxObjects());
	}
	{ ZoneScopedN("init.initLabTimingAndClose"); MC2_LOAD_SCOPE("init.initLabTimingAndClose"); initLabTimingAndClose(); }
	// Support craft use the native prop renderer too: register their geometry
	// before the immutable buffers close, while still behind the loading screen.
	{ ZoneScopedN("init.preloadMissionSupportAtLoad"); MC2_LOAD_SCOPE("init.preloadMissionSupportAtLoad"); preloadMissionSupportAtLoad(); }
	mission_phase_mark("mission_support_ready");
	{ ZoneScopedN("init.initFinalizeGeometry"); MC2_LOAD_SCOPE("init.initFinalizeGeometry"); initFinalizeGeometry(); }
	graphics::pump_loading_events();
	mc2::content::reportMission(missionName);
	if (const unsigned stopCount = mc2::stops::count(); stopCount > 0) {
		char kept[mc2::stops::kKept * (mc2::stops::kLineMax + 1) + 1];
		const std::size_t keptBytes = mc2::stops::last(kept);
		mc2::fmt::print_err("[STOPS] mission={} count={}\n{}", mc2::fmt::safe(missionName), stopCount, std::string_view(kept, keptBytes));
	}
}
