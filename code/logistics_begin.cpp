// Logistics: beginMission, DoBeginMission, initializeLogData, the full-screen video player and the results host-left dialog.
// Declared in the class headers; shared names in logistics_internal.h.
#include "logistics_internal.h"
#include "campaign_extra_game.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include <format>
#include <string_view>
#include <filesystem>
#include "mc2fmt.h"
#include "../GameOS/gameos/gos_render.h"
#include "mission_load_guard.h"
#include "game_rules.h"
#include "menu_save.h"

using enum MissionLoadType;


//-----------------------------------------------------------------------------

extern unsigned MultiPlayTeamId;
extern unsigned MultiPlayCommanderId;

int _stdcall Logistics::beginMission(void*, int, void*[])
{
	const graphics::HangLoadScope missionLoad;
	const graphics::MainPhaseRestore callerPhase;
	graphics::main_phase("mission_load_begin");

	if (MPlayer)
		MPlayer->setMode(MULTIPLAYER_MODE_LOADING);

	char commandersToLoad[MAX_MC_PLAYERS][3] = {{0, 0, 0}, {1, 1, 1}, {2, 2, 2}, {3, 3, 3}, {4, 4, 4}, {5, 5, 5}, {6, 6, 6}, {7, 7, 7}};
	MissionLoadType missionLoadType = LogisticsData::instance->skipLogistics() ? 
							MISSION_LOAD_SP_QUICKSTART : MISSION_LOAD_SP_LOGISTICS;
	if (MPlayer) {
		//---------------------------
		// Calc valid commanderIDs...
		long curCommanderID = 0;
		for (long CID = 0; CID < MAX_MC_PLAYERS; CID++) {
			MPlayer->availableCIDs[CID] = true;
			if (MPlayer->playerInfo[CID].player && (MPlayer->playerInfo[CID].commanderID > -1)) {
				if (CID != curCommanderID) {
					long oldCommanderID = CID;
					MPlayer->playerInfo[CID].commanderID = curCommanderID;
					memcpy(&MPlayer->playerInfo[curCommanderID], &MPlayer->playerInfo[CID], sizeof(MC2Player));
					MPlayer->playerInfo[CID].player = nullptr;
					MPlayer->playerInfo[CID].commanderID = -1;
					for (auto & j : MPlayer->playerList)
						if (j.player == MPlayer->playerInfo[curCommanderID].player)
							j.commanderID = curCommanderID;
					if (oldCommanderID == MPlayer->commanderID)
						MPlayer->commanderID = curCommanderID;
				}
				MPlayer->availableCIDs[curCommanderID] = false;
				curCommanderID++;;
			}
		}
		//----------------------
		// Calc valid teamIDs...
		long curTeamID = 0;
		for (long teamID = 0; teamID < MAX_MC_PLAYERS; teamID++) {
			bool teamFound = false;
			for (auto & i : MPlayer->playerInfo)
				if (i.player && (i.team == teamID)) {
					i.team = curTeamID;
					teamFound = true;
				}
			if (teamFound)
				curTeamID++;
		}
		if (MPlayer->isHost()) {
			// Determine drop zone order here...
			char dropZoneList[8];
			char hqs[MAX_TEAMS];
			if (MPlayer->missionSettings.missionType == MISSION_TYPE_OTHER) {
				bool goodToLoad = mission->calcComplexDropZones(const_cast<char*>(LogisticsData::instance->getCurrentMission().c_str()), dropZoneList);
				if (!goodToLoad)
					STOP(("Logisitics.beginMission: teams do not match up for complex mission"));
				for (long i = 0; i < MAX_TEAMS; i++)
					hqs[i] = i;
				}
			else
				MPlayer->calcDropZones(dropZoneList, hqs);
			if (MPlayer->missionSettings.quickStart)
				for (long i = 0; i < MAX_MC_PLAYERS; i++) {
					MPlayer->commandersToLoad[i][0] = static_cast<long>(dropZoneList[i]); //MPlayer->playerInfo[i].commanderID;
					MPlayer->commandersToLoad[i][1] = static_cast<long>((dropZoneList[i] > -1)) ? MPlayer->playerInfo[dropZoneList[i]].team : 0;
					MPlayer->commandersToLoad[i][2] = hqs[i];
				}
			else
				for (long i = 0; i < MAX_MC_PLAYERS; i++) {
					MPlayer->commandersToLoad[i][0] = dropZoneList[i]; //-1;
					MPlayer->commandersToLoad[i][1] = (dropZoneList[i] > -1) ? MPlayer->playerInfo[dropZoneList[i]].team : 0; //-1;
					MPlayer->commandersToLoad[i][2] = hqs[i];
				}
			MPlayer->sendMissionSetup(nullptr, 0, nullptr);
		}
		graphics::main_phase("mission_load_wait_start");
		if (!MPlayer->waitTillStartLoading()) {
			// SERVER DROPPED
			return(0);
		}
		if (MPlayer->commandersToLoad[0][0] < -1)
			PAUSE(("Logistics.beginMission: bad commandersToLoad"));
		for (long i = 0; i < MAX_MC_PLAYERS; i++) {
			commandersToLoad[i][0] = MPlayer->commandersToLoad[i][0];
			commandersToLoad[i][1] = MPlayer->commandersToLoad[i][1];
			commandersToLoad[i][2] = MPlayer->commandersToLoad[i][2];
		}
		if (MPlayer->missionSettings.quickStart) {
			MultiPlayTeamId = MPlayer->playerInfo[MPlayer->commanderID].team;
			if ( MultiPlayTeamId == 0xffffffffu )
				STOP(("Bad commanderID"));
			MultiPlayCommanderId = MPlayer->commanderID;
			if ( MultiPlayCommanderId == 0xffffffffu )
				STOP(("Bad commanderID"));
			missionLoadType = MISSION_LOAD_MP_QUICKSTART;
			}
		else {
			MultiPlayTeamId = MPlayer->playerInfo[MPlayer->commanderID].team;
			MultiPlayCommanderId = MPlayer->commanderID;
			missionLoadType = MISSION_LOAD_MP_LOGISTICS;
		}
		long maxTeam = -1;
		for (int i = 0; i < MAX_MC_PLAYERS; i++)
			if (MPlayer->playerInfo[i].team > maxTeam)
				maxTeam = MPlayer->playerInfo[i].team;
		MPlayer->numTeams = maxTeam + 1;
		}
	else if (missionLoadType == MISSION_LOAD_SP_LOGISTICS) {
		commandersToLoad[0][0] = -1;
		commandersToLoad[0][1] = -1;
		commandersToLoad[0][2] = -1;
	}
	else {
		commandersToLoad[0][0] = 0;
		commandersToLoad[0][1] = 0;
		commandersToLoad[0][2] = -1;
	}

	if (mission)
		mission->destroy();

	long numPlayers = 1;
	if ( MPlayer )
		MPlayer->getPlayers(numPlayers);
	long numMoversPerCommander[MAX_MC_PLAYERS] = {12, 12, 12, 9, 7, 6, 5, 4};
	glm::vec3 dropZoneList[255]; // ubsurdly large, but sometimes we overrun this.
	long dropZoneID = 0;
	if (MPlayer) {
		//dropZoneID = MPlayer->commanderID;
		for (long i = 0; i < MAX_MC_PLAYERS; i++)
			if (commandersToLoad[i][0] == MPlayer->commanderID) {
				dropZoneID = i;
				break;
			}
		useUnlimitedAmmo = MPlayer->missionSettings.unlimitedAmmo;
	}

	graphics::main_phase("mission_load_init");
	// What Mission::init changes outside the mission: a refused load gives it back, so the campaign is as it was.
	const auto rulesBefore = mc2::rules::current();
	const bool rulesPublishedBefore = mc2::rules::g_published;
	const auto strikesBefore = LogisticsData::instance->strikes;
	const auto pointsBefore = LogisticsData::instance->getResourcePoints();
	const auto heldBefore = LogisticsData::instance->scriptMoney.held;
	const std::string missionToLoad = LogisticsData::instance->getCurrentMission();
	const auto load = [&] {
		mission->init(missionToLoad.c_str(), missionLoadType, dropZoneID, dropZoneList, commandersToLoad, numMoversPerCommander[numPlayers - 1]);
	};
	// A failed match load needs the other players told before anyone returns: it stays as it is.
	std::optional<mc2::LoadFailure> refused;
	if (MPlayer)
		load();
	else
		refused = mc2::guardedMissionLoad(load);
	if (refused) {
		MC2_LOG(Core, Error, "[LOAD_ABORT] mission={} reason={}", missionToLoad, refused->reason);
		mission->destroy();
		loadProgress = mc2::progressAfterAbortedLoad(loadProgress);   // Mission::start never ran, so nothing else takes the load-progress art off the menu
		mc2::rules::publish(rulesBefore);
		mc2::rules::g_published = rulesPublishedBefore;
		LogisticsData::instance->strikes = strikesBefore;
		LogisticsData::instance->setResourcePoints(pointsBefore);
		LogisticsData::instance->scriptMoney.held = heldBefore;
		mc2::pendingSaveNotice = std::format("This mission could not be loaded: {}. Your campaign is unchanged.", refused->reason);
		return kLoadRefused;
	}
	extern int g_lightProbeSetupPath; g_lightProbeSetupPath = 3; // [GPUPROPS v1] post mission->init

	LogisticsData::instance->rpJustAdded = 0;

	if (MPlayer) {
		if (missionLoadType == MISSION_LOAD_MP_LOGISTICS) {
			auto list = LogisticsData::instance->getForceGroup();

			long dropZoneIndex = 0;
			long numMechs = 0;
			for ( auto iter = list.begin(); iter != list.end(); ++iter ) {
				numMechs++;
				if ( !(*iter)->getPilot() )
					continue;
				CompressedMech mechData;
				mechData.lastMech = (std::ssize(list) == numMechs);
				mechData.objNumber =  (*iter)->getFitID();
				mechData.commanderID = MPlayer->commanderID;
				mechData.baseColor = MPlayer->colors[MPlayer->playerInfo[MPlayer->commanderID].baseColor[BASECOLOR_TEAM]];
				mechData.highlightColor1 = MPlayer->colors[MPlayer->playerInfo[MPlayer->commanderID].stripeColor];
				mechData.highlightColor2 = MPlayer->colors[MPlayer->playerInfo[MPlayer->commanderID].stripeColor];
				strcpy(mechData.pilotFile, (*iter)->getPilot()->getFileName().c_str());
				strcpy(mechData.mechFile, (*iter)->getFileName().c_str());
				strcpy(mechData.variantName, (*iter)->getName().c_str());
				mechData.variantNum = (*iter)->getVariant()->getFileID();
				mechData.cBills = (*iter)->getVariant()->getCost();
				mechData.pos[0] = dropZoneList[dropZoneIndex].x;
				mechData.pos[1] = dropZoneList[dropZoneIndex++].y;
				mechData.designerMech = (*iter)->getVariant()->isDesignerMech();
				mechData.numComponents = (*iter)->getComponentCount();
				if (mechData.numComponents)	{
					long* componentList = static_cast<long*>(std::malloc(sizeof(long) * mechData.numComponents));
					long otherCount = mechData.numComponents;
					(*iter)->getComponents(otherCount, componentList);
					if (otherCount != mechData.numComponents)
						STOP(("Heidi's getComponentCount does not agree with count returned from getComponents"));
					for (long i = 0; i < mechData.numComponents; i++)
						mechData.components[i] = static_cast<unsigned char>(componentList[i]);
					std::free(componentList);
				}
				MPlayer->sendMissionSetup(nullptr, 1, &mechData);
			}

			graphics::main_phase("mission_load_wait_mech_data");
			if (!MPlayer->waitTillMechDataReceived()) {
				// SERVER DROPPED
				mission->destroy();
				return(0);
			}
	
			ObjectManager->numMechs = 0;
			ObjectManager->numVehicles = 0;
			graphics::main_phase("mission_load_add_mechs");
			for (long i = 0; i < MAX_MC_PLAYERS; i++) {
				if (MPlayer->mechDataReceived[i]) {
					for (long j = 0; j < 12; j++) {
						if (MPlayer->mechData[i][j].objNumber > -1) {
							MoverInitData data;
							memset(&data, 0, sizeof(MoverInitData));
							data.objNumber = MPlayer->mechData[i][j].objNumber;
							data.rosterIndex = 255;
							data.controlType = 2;
							data.controlDataType = 1;
							data.position.x = MPlayer->mechData[i][j].pos[0];
							data.position.y = MPlayer->mechData[i][j].pos[1];
							data.position.z = 0.0;
							data.rotation = 0;
							data.teamID = MPlayer->playerInfo[MPlayer->mechData[i][j].commanderID].team;
							data.commanderID = MPlayer->mechData[i][j].commanderID;
							data.baseColor = MPlayer->mechData[i][j].baseColor;
							data.highlightColor1 = MPlayer->mechData[i][j].highlightColor1;
							data.highlightColor2 = MPlayer->mechData[i][j].highlightColor2;
							data.gestureID = 2;
							data.active = 1;
							data.exists = 1;
							data.capturable = 0;
							data.icon = 0;
							
							strcpy(data.pilotFileName, MPlayer->mechData[i][j].pilotFile);
							strcpy(data.brainFileName, "pbrain");
							strcpy(data.csvFileName, MPlayer->mechData[i][j].mechFile);
							data.numComponents = MPlayer->mechData[i][j].numComponents;
							for (long k = 0; k < MPlayer->mechData[i][j].numComponents; k++)
								data.components[k] = MPlayer->mechData[i][j].components[k];
							long moverHandle = mission->addMover(&data);
							if (moverHandle < 1)
								STOP(("Logistics.beginMission: unable to addMover"));
							MoverPtr mover = static_cast<MoverPtr>(ObjectManager->get(moverHandle));
							if (!mover)
								STOP(("Logistics.beginMission: NULL mover"));
							if (mover->getObjectClass() != BATTLEMECH)
								STOP(("Logistics.beginMission: not a mech"));
							(static_cast<BattleMech*>(mover))->cBills = MPlayer->mechData[i][j].cBills;
							strcpy((static_cast<BattleMech*>(mover))->variantName, MPlayer->mechData[i][j].variantName);
							data.variant = MPlayer->mechData[i][j].variantNum;
						}
					}
				}
			}
		}
		else // gotta update pilot availability
		{
			graphics::main_phase("mission_load_update_pilots");
			// More than 256 pilots (a mod's pilots.csv) left the array unfilled and the loop below read 256 garbage pointers.
			std::vector<LogisticsPilot*> pilots( std::max( 256, LogisticsData::instance->getPilotCount() ) );
			long count = static_cast<long>( pilots.size() );
			if ( LogisticsData::instance->getPilots( pilots.data(), count ) != 0 )
				count = 0;

			for ( int i = 0; i < count; i++ )
			{
				pilots[i]->setUsed(0);
			}

			Team* pTeam = Team::home;

			if ( pTeam )
			{
				for (int i = pTeam->getRosterSize() - 1; i > -1; i-- )
				{
					Mover* pMover = static_cast<Mover*>(pTeam->getMover( i ));
					if ( pMover && pMover->getPilot() && commanderIsHome(pMover->getCommander()) )
					{
						LogisticsPilot* pPilot = LogisticsData::instance->getPilot( pMover->getPilot()->getName() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
						if ( pPilot )
							pPilot->setUsed( true );
					}
				}
			}
					

		}
		
		CompressedMech mechData;
		mechData.commanderID = MPlayer->commanderID;
		MPlayer->sendMissionSetup(nullptr, 2, &mechData);
		graphics::main_phase("mission_load_wait_loaded");
		if (!MPlayer->waitTillMissionLoaded()) {
			// SERVER DROPPED
			mission->destroy();
			return(0);
		}

		}
	else if (missionLoadType == MISSION_LOAD_SP_LOGISTICS) {
		auto list = LogisticsData::instance->getForceGroup();

		float rotation = std::ssize(list) ? 360.f/std::ssize(list) : 0.f;

		MoverInitData data;
		memset( &data, 0, sizeof( data ) );
		data.rosterIndex = 255;
		data.controlType = 2;
		data.controlDataType = 1;
		data.position = glm::vec3(0.0f); // need to get the drop zone location
		data.rotation = 0;
		data.teamID = Team::home->getId();
		data.commanderID = Team::home->getId();
		data.active = 1;
		data.exists = 1;
		data.capturable = 0;
		data.baseColor = prefs.baseColor;
		data.highlightColor1 = prefs.highlightColor;
		data.highlightColor2 = prefs.highlightColor;
		

		strcpy( data.pilotFileName, "pmw00031" );
		strcpy( data.brainFileName, "pbrain" );
	
		glm::vec3 vector;
		vector.x = 0.f;
		vector.y = 1.f;
		vector.z = 0.f;
		glm::vec3 scaled;
		// A mech that does not deploy is never dropped silently: counted, logged and reported to the player (MECH-NO-DROP).
		std::vector<std::string> notDeployed;
		auto noteNotDeployed = [&](LogisticsMech* mech, std::string_view reason) {
			const std::string who = mech->getVariant() ? mech->getVariant()->getName() : mech->getFileName();
			MC2_LOG(Core, Error, "[DROP_FAIL] mech={} reason={}", who, reason);
			notDeployed.push_back( std::format( "{} ({})", who, reason ) );
			// No mover carries it into the mission, so the victory clear-out of the force group would delete it: it stays in the inventory, pilot freed.
			LogisticsData::instance->removeMechFromForceGroup( mech, true );
		};
		// With the damage and the wounds of earlier missions (none unless the campaign keeps them).
		const auto startAsLeft = [](LogisticsMech& mech, long handle) {
			mc2::extra::apply( mech.damage, handle );
			if ( mech.getPilot()->wounds )
				if ( auto* mover = static_cast<Mover*>( ObjectManager->get( handle ) ); mover && mover->getPilot() ) mover->getPilot()->setWounds( static_cast<float>( mech.getPilot()->wounds ) );
		};
		graphics::main_phase("mission_load_add_mechs");
		for (auto & iter : list) {
			scaled = vector;
			scaled *= 128.;
			data.position = dropZoneList[0] + scaled;
			//data.position = dropZoneList[dropZoneIndex++];
			data.objNumber = iter->getFitID();
			// Only the stem is read back (mission_movers addMover): with its folder a long mod chassis name ran over objNumber.
			mc2::fmt::to_buf( data.csvFileName, "{}", std::filesystem::path( iter->getFileName() ).stem().string() );
			if ( !iter->getPilot() )
			{
				noteNotDeployed( iter, "no pilot assigned" );
				continue;
			}
			mc2::fmt::to_buf( data.pilotFileName, "{}", iter->getPilot()->getFileName() );
			data.overrideLoadedPilot = true;
			data.gunnerySkill = iter->getPilot()->getGunnery();
			data.pilotingSkill = iter->getPilot()->getPiloting();

			memcpy(data.specialtySkills,iter->getPilot()->getSpecialtySkills(),sizeof(bool) * NUM_SPECIALTY_SKILLS);
			if ( !iter->getVariant()->isDesignerMech())
			{		
				data.variant = 0;
				if ( const long mover = mission->addMover( &data, iter); mover <= 0 )
					noteNotDeployed( iter, "the loadout does not fit the mech" );
				else startAsLeft( *iter, mover );
			}
			else
			{
				data.variant = iter->getVariant()->getFileID();
				if ( const long mover = mission->addMover( &data ); mover <= 0 )
					noteNotDeployed( iter, "the mech could not be created" );
				else startAsLeft( *iter, mover );
			}
			Rotate( vector, rotation );
		}
		if ( !notDeployed.empty() )
		{
			std::string line = std::to_string( notDeployed.size() ) + " of " + std::to_string( std::ssize(list) ) + " mechs could not deploy:";
			for ( const auto& n : notDeployed ) line += " " + n + ";";
			MC2_LOG(Core, Error, "[DROP_FAIL] {}", line);
			LogisticsData::instance->setLoadNotice( line );
		}
	}

/*	if (MPlayer) {
		if (MPlayer->isHost())
			MPlayer->serverCID = MPlayer->commanderID;
		else {
			for (long i = 0; i < MAX_MC_PLAYERS; i++)
				if (MPlayer->serverPlayer && (MPlayer->playerList[i].player == MPlayer->serverPlayer))
					MPlayer->serverCID = MPlayer->playerList[i].commanderID;
			if (MPlayer->serverCID == -1)
				STOP(("Logistics.beginMission: bad serverCID"));
		}
	}
*/
	// VPL-#11: absorb any mech types registered post-Mission::init-finalize
	// by the SP force-group addMover waves above (logistics.cpp:675/780/785).
	// No-op unless a late type was staged. MUST be before any render --
	// the next render is gated by mission->update() at :808 (adversarial-
	// review no-render-in-gap invariant).
	graphics::main_phase("mission_load_finalize_mechs");
	GpuMechBatcher::instance().finalizePending();

	graphics::main_phase("mission_load_init_mechs");
	mission->missionInterface->initMechs();

	graphics::main_phase("mission_load_camera_activate");
	eye->activate();
	graphics::main_phase("mission_load_camera_update");
	eye->update();
	mission->start();
	graphics::main_phase("mission_load_update");
	mission->update(); // force this, so we don't render first

	if (MPlayer) {
		CompressedMech mechData;
		mechData.commanderID = MPlayer->commanderID;
		graphics::main_phase("mission_load_setup_sync");
		MPlayer->sendMissionSetup(nullptr, 4, &mechData);
		graphics::main_phase("mission_load_wait_setup");
		if (!MPlayer->waitTillMissionSetup()) {
			// SERVER DROPPED
				mission->destroy();
				return(0);
		}
		MPlayer->setMode(MULTIPLAYER_MODE_MISSION);
	}

	if (MPlayer && MPlayer->hostLeft) {
		mission->destroy();
		return(0);
	}

	return(1);
}

int Logistics::DoBeginMission()
{

#ifndef TEST_SHELL
//---------------------------
// Networking startup code...
#if 0
	/*MPlayer->launchedFromLobby =*/ gos_NetCheckLobby();
	Environment.NetworkGame = TRUE;
	if (!MPlayer->launchedFromLobby) {
		if (!gos_NetStartGame(0)) {
			//gos_TerminateApplication();
			return;
		}
	}
#endif				

if (!MPlayer) {
	logistics->setLogisticsState(log_DONE);
	soundSystem->playBettySample(BETTY_NEW_CAMPAIGN);
}

#endif	//TEST_SHELL

	return 0;

}

void Logistics::initializeLogData()
{
	ZoneScopedN("Logistics::initializeLogData");
	LogisticsData::instance->removeMechsInForceGroup();

	{ ZoneScopedN("Logistics::initializeLogData LogisticsData::initFast");
	LogisticsData::instance->initFast();
	}
	Team* pTeam = Team::home;

	if ( pTeam )
	{
		for ( int i = pTeam->getRosterSize() - 1; i > -1; i-- )
		{
			Mover* pMover = static_cast<Mover*>(pTeam->getMover( i ));
			if (!pMover || !pMover->getPilot())
				continue;
			LogisticsPilot* pPilot = LogisticsData::instance->getPilot(pMover->getPilot()->getName()).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);

			DWORD base, highlight1, highlight2;
			(static_cast<Mech3DAppearance*>(pMover->getAppearance()))->getPaintScheme( base, highlight1, highlight2 );
			
			
			if ( pMover->getObjectType()->getObjectTypeClass() == BATTLEMECH_TYPE )
			{
				LogisticsVariant* pVar = LogisticsData::instance->getVariant( (static_cast<BattleMech*>(pMover))->variantName ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
				LogisticsData::instance->addMechToInventory( 
					pVar, 1, pPilot,
					base, highlight1, highlight2 );
			}
		}
	}
}

void Logistics::playFullScreenVideo( mc2::czstring fileName )
{
	if ( !fileName || !fileName[0])
		return;

	// MC2_BOOT_TO_BAY headless capture: skip all front-end fullscreen videos
	// (campaign intro PreVideo e.g. poarintro.bik, mission cutscenes) so the
	// automated boot reaches the bay/purchase screens deterministically instead
	// of sitting on the intro for the capture window. Only with MC2_MENU_CANARY_SKIP_INTRO:
	// run_smoke --via-menu boots the campaign too and plays the videos like a player.
	if ( harnessSkipsVideos( mc2::gate::isNonEmpty<"MC2_BOOT_TO_BAY">(), mc2::gate::isNonEmpty<"MC2_BOOT_LOAD_SAVE">(), mc2::gate::get<"MC2_MENU_CANARY_SKIP_INTRO">() ) )
	{
		MC2_EVENT(Core, "VIDEO", 1, "event=skip name={} reason=boot_to_bay", std::string_view( fileName ));
		return;
	}

	FullPathFileName path;
	path.init( moviePath, fileName, ".bik" );

	// Fossil 800x600 pixel strip removed (was top=100 bottom=500, a
	// 400-px band that made "Houses Divided" / CNB News campaign
	// cutscenes float at the top of high-res displays with large
	// black padding below). Use the full window; letterbox math in
	// mc2video.cpp keeps source aspect correct regardless of output
	// resolution.
	RECT movieRect;
	movieRect.top    = 0;
	movieRect.left   = 0;
	movieRect.right  = Environment.screenWidth;
	movieRect.bottom = Environment.screenHeight;

	bMovie = std::make_unique_for_overwrite<MC2Movie>();
	movieSkip.reset();
	bMovie->init(path,movieRect,true);
	MC2_EVENT(Core, "VIDEO", 1, "event=play name={}", std::string_view( fileName ));

	soundSystem->stopDigitalMusic();
}

void Logistics::setResultsHostLeftDlg( mc2::czstring pName )
{
	if ( missionResults && logisticsState == log_RESULTS )
	{
		missionResults->setHostLeftDlg( pName );
	}
}
