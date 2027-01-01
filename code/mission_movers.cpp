// Mission: createPartObject, addMover, removeMover, tradeMover, drop zones and gate queries.
#include "sim_world_trace.h"
// Declared in the class headers; shared names in mission_internal.h.
#include "mission_internal.h"
#include "content_error.h"
#include "package_chassis.h"
#include "spawn_tree_clear.h"
#include <string>
#include "mc2fmt.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/load_scope.h"
#include <chrono>
#include <filesystem>
#include "bounded_text.h"
#include "mission_input_guard.h"
#include "mission_init_caps.h"
#include "match_keys.h"
#include "gameos_debug_keys.h"
#include "net/runtime.h"
static_assert(CONTROL_PLAYER == mc2::match::kKeyboardControl);

// The control type a mission part gets: the keyboard type only outside a match and with developer keys (match_keys.h).
static long keyboardOrOther(long authoredType) {
	return mc2::match::controlFor(static_cast<int>(authoredType), mc2::net::active(), gosdebugkeys::devKeysOn());
}




bool Mission::createPartObject (long partIndex, MoverPtr mover) {

	// Names the unit and the mission, whatever the reason is.
	auto refusal = [&](const char* why) {
		return std::string(why) + " (part " + std::to_string(partIndex) + ", mission " + missionFileName + ")";
	};

	//-----------------------------------
	// All parts are movers in this game!
	
	//
	// This could NEVER have worked.  Destroyeds still need to be created.  Otherwise,
	// why is there code inside this IF which checks if destroyed?  I blame Glenn's Crazy Bracing Style!
	// Create the part just like always, just start it disabled.
	// 
	// If the mech is not on OUR team, you can recover it during the mission.
	// If the mech IS on our team, it starts shutdown and NOT added to Heidi's interface.
	// When we get close enough to it, it adds itself to Heidi's world and we can command it!
	if (parts[partIndex].objectWID == 0)
	{
		ObjectTypePtr objType = ObjectManager->getObjectType(parts[partIndex].objNumber);
		Assert(objType != nullptr, partIndex, " Mission.createPartObject: unable to get objType ");
		if (!objType)
			return(false);
		// Mod-tolerance: if objType is a stub (no appearance name) but the
		// mission provided a CSVFile, back-fill it so BattleMech::init can
		// open the chassis .csv. Without this, stub-only mechs crash at
		// strlen(NULL) inside FullPathFileName::init(csvName).
		if (objType && !objType->getAppearanceTypeName() && parts[partIndex].csvFile[0]) {
			objType->setAppearanceTypeName(parts[partIndex].csvFile);
		}
		parts[partIndex].objectWID = mover->getWatchID();
		{ MC2_LOAD_SCOPE("spawn.mover.initType"); mover->init(true, objType); }
		mover->setAwake(parts[partIndex].active ? true : false);
		mover->setHandle(ObjectManager->getHandle(mover));

		//
		// Heidi, this is what needs to change in the mission.fit files!
		// -fs 12/7/99		A date which will live in Infamy.
		// Must also load Ground Vehicles the OLDen WAY until further notice.
		switch (mover->getObjectClass()) 
		{
			case BATTLEMECH:
				// A chassis .csv that does not open left a mech with no name, armor or weapons on the map.
				if ([&] { MC2_LOAD_SCOPE("spawn.mech.initVariant"); return mover->init(parts[partIndex].variantNum); }() != NO_ERR) {
					mc2::content::error(mc2::content::Kind::MissionData, std::to_string(parts[partIndex].objNumber).c_str(), refusal("cannot open mech csv; skipped"));
					MC2_DESTROY(mover, "invalid_content_csv");
					parts[partIndex].objectWID = 0;
					return(false);
				}
				break;

			case GROUNDVEHICLE:
			case ELEMENTAL:
			{
				const auto* package = packageChassisByTypeNum(parts[partIndex].objNumber);
				if (package || ObjectTypeManager::objectFile->seekPacket(parts[partIndex].objNumber) == NO_ERR)
				{
					FitIniFile profileFile;
					long result = package ? profileFile.open(package->fitPath.c_str()) : profileFile.open(ObjectTypeManager::objectFile,ObjectTypeManager::objectFile->getPacketSize());
					if (result != NO_ERR) {
						mc2::content::error(mc2::content::Kind::MissionData, std::to_string(parts[partIndex].objNumber).c_str(), refusal("cannot open mover profile; skipped"));
						MC2_DESTROY(mover, "invalid_content_profile");
						parts[partIndex].objectWID = 0;
						return(false);
					}

					if (result == NO_ERR) 
					{
						result = mover->init(&profileFile);
						if (result != NO_ERR) {
							mc2::content::error(mc2::content::Kind::MissionData, std::to_string(parts[partIndex].objNumber).c_str(), refusal("bad mover profile; skipped"));
							MC2_DESTROY(mover, "invalid_content_profile");
							parts[partIndex].objectWID = 0;
							return(false);
						}
					}
					
					profileFile.close();
				}
			}
			break;
		}

		{
			const long pilotId = parts[partIndex].pilot;
			if (!mc2::mission_input::pilotHandleUsable(pilotId, MAX_WARRIORS,
					pilotId > 0 && pilotId < MAX_WARRIORS && mc2::caps::warriorSlotInUse(MechWarrior::warriorList[pilotId]))) {
				mc2::content::error(mc2::content::Kind::MissionData, std::to_string(pilotId).c_str(), refusal("pilot id out of range or unallocated; mover skipped"));
				MC2_DESTROY(mover, "invalid_content_pilot");
				parts[partIndex].pilot = 0;
				parts[partIndex].objectWID = 0;
				return(false);
			}
		}
		mover->setPilotHandle(parts[partIndex].pilot);
		mover->setTeamId(parts[partIndex].teamId, true);
		mover->setSquadId(parts[partIndex].squadId);
		mover->calcWeaponEffectiveness(TRUE);
		mover->calcWeaponEffectiveness(FALSE);
		
		if (keyboardOrOther(parts[partIndex].controlType) == CONTROL_PLAYER)
			mover->setControl(CONTROL_PLAYER);
		else if (MPlayer)
			mover->setControl(MPlayer->isServer() ? CONTROL_AI : CONTROL_NET);
		else
			mover->setControl(CONTROL_AI);

		mover->setPosition(parts[partIndex].position);
		mover->setLastValidPosition(parts[partIndex].position);
		mover->setRotation(parts[partIndex].rotation);
		mover->setCommanderId(parts[partIndex].commanderID);

		switch (mover->getObjectClass()) {
			case BATTLEMECH: {
				(static_cast<BattleMechPtr>(mover))->captureable = parts[partIndex].captureable;

				AppearancePtr myActor = mover->getAppearance();

				if (MPlayer)
					myActor->resetPaintScheme( MPlayer->colors[MPlayer->playerInfo[mover->commanderId].stripeColor],
											   MPlayer->colors[MPlayer->playerInfo[mover->commanderId].stripeColor],
											   MPlayer->colors[MPlayer->playerInfo[mover->commanderId].baseColor[BASECOLOR_TEAM]]);
				else {
					if (mover->getCommanderId() == Commander::home->getId())
						myActor->resetPaintScheme(prefs.highlightColor, prefs.highlightColor, prefs.baseColor);
					else
						myActor->resetPaintScheme(parts[partIndex].highlightColor1,
												parts[partIndex].highlightColor2,
												parts[partIndex].baseColor);
					//myActor->setGesture(parts[partIndex].gestureId);  DOn't do this unless you want the mechs to start shutdown and power up!
				}
				}
				break;
			case GROUNDVEHICLE: {
				AppearancePtr myActor = mover->getAppearance();
				if (MPlayer)
					myActor->resetPaintScheme(MPlayer->colors[MPlayer->playerInfo[mover->commanderId].stripeColor],
											  MPlayer->colors[MPlayer->playerInfo[mover->commanderId].stripeColor],
											  MPlayer->colors[MPlayer->playerInfo[mover->commanderId].baseColor[BASECOLOR_TEAM]]);
				else {
					if (mover->getCommanderId() == Commander::home->getId())
						myActor->resetPaintScheme(prefs.highlightColor, prefs.highlightColor, prefs.baseColor);
					else
						myActor->resetPaintScheme(parts[partIndex].highlightColor1,
												  parts[partIndex].highlightColor2,
												  parts[partIndex].baseColor);
					//myActor->setGesture(parts[partIndex].gestureId);  DOn't do this unless you want the mechs to start shutdown and power up!
				}
				}
				break;
			case ELEMENTAL:
				break;
		}


		if (MPlayer) {
			MPlayer->addToMoverRoster(static_cast<MoverPtr>(ObjectManager->getByWatchID(parts[partIndex].objectWID)));
			MPlayer->addToPlayerMoverRoster(parts[partIndex].commanderID, static_cast<MoverPtr>(ObjectManager->getByWatchID(parts[partIndex].objectWID)));
			if (parts[partIndex].commanderID == MPlayer->commanderID)
				MPlayer->addToLocalMovers(static_cast<MoverPtr>(ObjectManager->getByWatchID(parts[partIndex].objectWID)));
		}

		if (parts[partIndex].exists)
		{
			mover->setExists(true);
		}
		else
			MC2_DESTROY(mover, "mission_load_inactive");

		if (parts[partIndex].destroyed) 
		{
			// Commander::home is this PC's own commander (MPlayer->commanderID), so in a match both PCs must pick one branch for every part.
			if (mc2::mission_input::destroyedPartShutsDown(MPlayer != nullptr, mover->getCommanderId(), Commander::home->getId()))
			{
				mover->setStatus(OBJECT_STATUS_SHUTDOWN);
				mover->startDisabled = false;
				if (mover->sensorSystem)
					mover->sensorSystem->broken = true;	// no sensor picture until it joins (mechs did this in their first update)
				mover->setOnGUI(false);		//Even for non-player Team Parts.  It only FALSE if we link up with it later!!!!!
			}
			else
			{
				mover->setStatus(OBJECT_STATUS_DISABLED);
				mover->disable( UNDETERMINED_DEATH );
				mover->startDisabled = true;
				if (mover->sensorSystem)
					mover->sensorSystem->disable();
				mover->setOnGUI(true);		//Even for non-player Team Parts.  It only FALSE if we link up with it later!!!!!
			}
		}
		else
		{
			mover->setOnGUI(true);		//Even for non-player Team Parts.  It only FALSE if we link up with it later!!!!!
		}
	}
	return(true);
}

long Mission::addMover (MoverInitData* moverSpec) {
	ZoneScopedN("Mission.AddMover");
	// Opt-in SUPPORT_PRELOAD_LATE: wall ms of this spawn and whether its type was cold (not yet loaded), the cost a
	// reinforcement pays when its type was not warmed behind the loading screen.
	struct SpawnTimer {
		std::chrono::steady_clock::time_point t0;
		long obj;
		bool cold;
		// Sub-phase laps (ms since the previous lap): pilot, brain (ABL preprocess), type (object type load), init (mover create +
		// profile), rest (paint, lists, sensors, tree clear).
		std::chrono::steady_clock::time_point last = t0;
		double lapMs[7] = {};  // 5 = newMech/newVehicle, 6 = profile init
		void lap(int i) {
			const auto now = std::chrono::steady_clock::now();
			lapMs[i] += std::chrono::duration<double, std::milli>(now - last).count();
			last = now;
		}
		~SpawnTimer() {
			if (mc2_diag::tagRequested("SUPPORT_PRELOAD_LATE")) {
				lap(4);
				mc2::fmt::print_out("[SPAWN_COST v1] obj={:d} cold_type={:d} ms={:.3f} pilot={:.3f} brain={:.3f} type={:.3f} new={:.3f} init={:.3f} profile={:.3f} rest={:.3f}\n", obj, cold ? 1 : 0,
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(),
					lapMs[0], lapMs[1], lapMs[2], lapMs[5], lapMs[3], lapMs[6], lapMs[4]);
			}
		}
	} spawnTimer{std::chrono::steady_clock::now(), moverSpec->objNumber, ObjectManager && ObjectManager->objTypeManager && !ObjectManager->objTypeManager->get(moverSpec->objNumber, false)};

	MechWarriorPtr pilot = MechWarrior::newWarrior();
	if (!pilot)
		STOP(("Too many pilots in this mission!"));
	// Every early return below must give the reserved pilot slot back; the mover owns it once setPilotHandle() has run.
	mc2::caps::SlotLease pilotLease(pilot, [](MechWarriorPtr w) { MechWarrior::freeWarrior(w); });

	FullPathFileName pilotFullFileName;
	pilotFullFileName.init(warriorPath, moverSpec->pilotFileName, ".fit");
			
	FitIniFile pilotFile;
		
	long result = pilotFile.open(pilotFullFileName);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1):
	// the pilot .fit is required external data; a failed open feeds a not-open
	// FitIniFile into pilot->init() below.
	MC2_VERIFY(result == NO_ERR, "Mission::addMover: pilot .fit open failed (%ld): %s",
		result, moverSpec ? moverSpec->pilotFileName : "(null)");
	// A failed pilot load leaves zero skills: weapon effectiveness becomes 0/0.
	// Reject the spawn before allocating a mover or registering it with the mission.
	if (result != NO_ERR) {
		return 0;
	}
	{ ZoneScopedN("Mission.AddMover.Pilot"); result = pilot->init(&pilotFile); }
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "Mission::addMover: pilot init failed (%ld)", result);

	pilotFile.close();
	if (result != NO_ERR) {
		return 0;
	}

	if (moverSpec->overrideLoadedPilot)
	{
		pilot->skills[MWS_GUNNERY] = pilot->skillRank[MWS_GUNNERY] = moverSpec->gunnerySkill;
		pilot->skills[MWS_PILOTING] = pilot->skillRank[MWS_PILOTING] = moverSpec->pilotingSkill;
		memcpy(pilot->specialtySkills,moverSpec->specialtySkills,sizeof(bool) * NUM_SPECIALTY_SKILLS);
		pilot->calcRank();
	}

	//*********************
	// NOTE: Need to send packet to other players in MP with new pilot and
	// mover data!
	//*********************

	spawnTimer.lap(0);
	long numErrors, numLinesProcessed;
	FullPathFileName brainFullFileName;
	if (MPlayer) {
		pilot->setBrainName("pbrain");
		brainFullFileName.init(warriorPath, "pbrain", ".abl");
		}
	else {
		pilot->setBrainName(moverSpec->brainFileName);
		brainFullFileName.init(warriorPath, moverSpec->brainFileName, ".abl");
	}
		
	{
		ZoneScopedN("Mission.AddMover.Brain");
		long moduleHandle = ABLi_preProcess(brainFullFileName, &numErrors, &numLinesProcessed);
		if (moduleHandle < 0 || numErrors != 0) mc2::content::error(mc2::content::Kind::MissionData, static_cast<const char*>(brainFullFileName), moduleHandle < 0 ? "brain ABL failed to load; unit has no brain (idle)" : "brain ABL compiled with errors; unit brain unusable");
		pilot->setBrain(moduleHandle);
	}
	spawnTimer.lap(1);

/*
typedef struct _MoverInitData {
	char			pilotFileName[50];
	char			brainFileName[50];
	char			profileName[50];
	long			objNumber;
	unsigned long	controlType;
	unsigned long	controlDataType;
	unsigned long	variant;
	float			position[2];
	long			rotation;
	char			teamID;
	char			commanderID;
	long			paintScheme;
	bool			active;
	bool			exists;
	char			icon;
	bool			capturable;
} MoverInitData;
*/
			//parts[i].gestureId = 2; // this has never changed
	ObjectTypePtr objType = ObjectManager->loadObjectType(moverSpec->objNumber, moverSpec->csvFileName[0] != '\0');
	if (!objType)
		objType = ObjectManager->getObjectType(moverSpec->objNumber);
	spawnTimer.lap(2);
	if (objType) {
		// The player's CSV is chosen in logistics. The map's cached object type
		// can have a different appearance at the same numeric slot.
		std::string chassis;
		if (moverSpec->csvFileName[0] && objType->getObjectTypeClass() == BATTLEMECH_TYPE &&
		    !packageChassisByTypeNum(moverSpec->objNumber)) {
			chassis = std::filesystem::path(moverSpec->csvFileName).stem().string();
			FullPathFileName csv;
			csv.init(objectPath, chassis.c_str(), ".csv");
			if (!fileExists(csv)) {
				mc2::content::error(mc2::content::Kind::ObjectType, chassis.c_str(), "chosen mech CSV missing; using map chassis");
				chassis.clear();
			}
		}
		MoverPtr mover = nullptr;
		switch (objType->getObjectTypeClass()) {
			case BATTLEMECH_TYPE:
				mover = static_cast<MoverPtr>(ObjectManager->newMech());
				break;
			case VEHICLE_TYPE:
				mover = static_cast<MoverPtr>(ObjectManager->newVehicle());
				break;
		}

		if (mover) 
		{
			spawnTimer.lap(5);
			{
				ZoneScopedN("Mission.AddMover.Init");
				if (chassis.empty()) mover->init(true, objType);
				else static_cast<BattleMech*>(mover)->initWithAppearance(true, objType, chassis);
			}
			spawnTimer.lap(3);
			mover->setAwake(moverSpec->active);
			mover->setHandle(ObjectManager->getHandle(mover));

			//
			// Heidi, this is what needs to change in the mission.fit files!
			// -fs 12/7/99		A date which will live in Infamy.
			// Must also load Ground Vehicles the OLDen WAY until further notice.
			switch (mover->getObjectClass()) {
				case BATTLEMECH: 
					{
						ZoneScopedN("Mission.AddMover.Variant");
						const long variantResult = chassis.empty() ? mover->init(moverSpec->variant)
							: static_cast<BattleMech*>(mover)->initFromChassis(moverSpec->variant, chassis);
						if (variantResult != NO_ERR) {
							mc2::content::error(mc2::content::Kind::ObjectType, std::to_string(moverSpec->objNumber).c_str(), std::string("mech chassis data failed to load; skipped (mission ") + missionFileName + ")");
							ObjectManager->freeMover(mover);
							return 0;
						}
					}
					break;
				case GROUNDVEHICLE:
				case ELEMENTAL:	
				{
					MC2_LOAD_SCOPE("spawn.vehicle.profile");
					const auto* package = packageChassisByTypeNum(moverSpec->objNumber);
					if (package || ObjectTypeManager::objectFile->seekPacket(moverSpec->objNumber) == NO_ERR)
					{
						FitIniFile profileFile;
						long result = package ? profileFile.open(package->fitPath.c_str()) : profileFile.open(ObjectTypeManager::objectFile,ObjectTypeManager::objectFile->getPacketSize());
						if (result != NO_ERR) {
							mc2::content::error(mc2::content::Kind::MissionData, std::to_string(moverSpec->objNumber).c_str(), std::string("cannot open mover profile; skipped (mission ") + missionFileName + ")");
							ObjectManager->freeMover(mover);
							return 0;
						}
	
						if (result == NO_ERR) 
						{
							{ ZoneScopedN("Mission.AddMover.Profile"); result = mover->init(&profileFile); }
							if (result != NO_ERR) {
								mc2::content::error(mc2::content::Kind::MissionData, std::to_string(moverSpec->objNumber).c_str(), std::string("bad mover profile; skipped (mission ") + missionFileName + ")");
								ObjectManager->freeMover(mover);
								return 0;
							}
						}
						
						profileFile.close();
					}
				}
				break;
			}

			spawnTimer.lap(6);
			mover->setPilotHandle(pilot->getIndex());
			pilotLease.commit();
			mover->setTeamId(moverSpec->teamID, true);
			mover->calcWeaponEffectiveness(true);
			mover->calcWeaponEffectiveness(false);
		
			if (keyboardOrOther(moverSpec->controlType) == CONTROL_PLAYER)
				mover->setControl(CONTROL_PLAYER);
			else if (MPlayer)
				mover->setControl(MPlayer->isServer() ? CONTROL_AI : CONTROL_NET);
			else
				mover->setControl(CONTROL_AI);

			mover->setPosition(moverSpec->position);
			mover->setLastValidPosition(moverSpec->position);
			mover->setRotation(moverSpec->rotation);
			mover->setCommanderId(moverSpec->commanderID);

			switch (mover->getObjectClass()) {
				case BATTLEMECH: {
					(static_cast<BattleMechPtr>(mover))->captureable = moverSpec->capturable;
					AppearancePtr myActor = mover->getAppearance();
					myActor->resetPaintScheme(moverSpec->highlightColor1,
											moverSpec->highlightColor2,
											moverSpec->baseColor);
					//myActor->setGesture(moverSpec->gestureID);  Don't do this unless you want things to start shutdown and power up!
					}
					break;
				case GROUNDVEHICLE:	{
					AppearancePtr myActor = mover->getAppearance();
					myActor->resetPaintScheme(moverSpec->highlightColor1,
											moverSpec->highlightColor2,
											moverSpec->baseColor);
					}
					break;
				case ELEMENTAL:
					break;
			}


			if (MPlayer) {
				MPlayer->addToMoverRoster(mover);
				MPlayer->addToPlayerMoverRoster(moverSpec->commanderID, mover);
				if (moverSpec->commanderID == MPlayer->commanderID)
					MPlayer->addToLocalMovers(mover);
			}

			if (moverSpec->exists)
				mover->setExists(true);
			else
				MC2_DESTROY(mover, "mission_load_inactive");

			//---------------------------------------------------------------------------------
			// If we're not playing multiplayer, make sure all home commander movers have their
			// localMoverId set to 0, so the iface can at least check if a mover is player
			// controlled...
			if (!MPlayer && (Commander::home->getId() == moverSpec->commanderID))
				mover->setLocalMoverId(0);

			ObjectManager->modifyMoverLists(mover, MOVERLIST_ADD);
			// TEAM-COMMANDER-OWNERSHIP-1 audit: the only id-indexed access to the
			// static Team::teams[] that survives OUTSIDE init's now-bounded create
			// loops. moverSpec->teamID is a file/save-supplied char (MoverInitData)
			// that indexes Team::teams[MAX_TEAMS] and is immediately dereferenced --
			// a bad/mod-supplied id is an OOB read + NULL/garbage deref (companion to
			// the init-side A5 write guards). Bound the index AND require the slot to
			// have been created before the addToRoster deref; log mode skips the
			// roster add for the malformed mover instead of AVing.
			if (MC2_VERIFY_BOUNDS(moverSpec->teamID, MAX_TEAMS, "Mission::addMover moverSpec->teamID") &&
				MC2_VERIFY_NOTNULL(Team::teams[moverSpec->teamID], "Mission::addMover Team::teams[teamID]"))
				Team::teams[moverSpec->teamID]->addToRoster(mover);
			missionInterface->addMover(mover);
			if (auto* appearance = mover->getAppearance()) {
				mover->unitAnimation = appearance->pinnedSimulationAnimation();
				mover->simulationPose = appearance->simPose;
				appearance->setObjectParameters(mover->getPosition(), mover->getRotation(), mover->drawFlags,
					mover->getTeamId(), 0);
				appearance->refreshSimPose();
			}

			for (long i = 0; i < ObjectManager->getNumMovers(); i++) {
				MoverPtr curMover = ObjectManager->getMover(i);
				if (!curMover->isDisabled()) {
					if (curMover->sensorSystem)
						curMover->sensorSystem->scanMover(mover);
					if ( curMover->getPilot() )
						curMover->getPilot()->triggerAlarm(PILOT_ALARM_NEW_MOVER, mover->getWatchID());
				}
			}
	
			if (moverSpec->numComponents > 0) {
				if (mover->getObjectClass() != BATTLEMECH ||
					!static_cast<BattleMechPtr>(mover)->resetComponents(moverSpec->numComponents, moverSpec->components))
				{
					mc2::content::error(mc2::content::Kind::WeaponAmmo, moverSpec->pilotFileName, "cannot fit mover loadout");
					removeMover(mover);
					return 0;
				}
			}	

            // sebi: !NB
            // set it so that object wil be drawn!!!
            // currently seems that newly created gvehicl wilnot be drawn because isOnGui set to false
            // (actually it was not initialized at all until I added it to GroundVehicle::init)
            // and if isOnGui == false, then alphaValue will be set to 0x00 (see gvehicl.cpp) and renderer will not render it because
            // there is no case in legacy texture manager::renderLists() for only MC2_DRAWALPHA flag
            // how it works on Windows... who knows.
			mover->setOnGUI(true);

			// Campaign player mechs and reinforcements arrive after terrain load.
			// Resolve their initial footprint with the stock tree contact too.
			mc2::clearSpawnTrees(*mover,
				std::span(ObjectManager->terrainObjects, static_cast<size_t>(ObjectManager->numTerrainObjects)),
				[](auto* tree, auto* spawned) {
					tree->getObjectType()->handleCollision(tree, spawned);
				});
			MC2_WORLD_EVENT("spawn_mover", mover, 0);
			return(mover->getHandle());
		}
	}
	else
		return -1;

	return(0);
}


long Mission::addMover (MoverInitData* moveSpec, LogisticsMech* mechData)
{
  
	MoverInitData mData;
	memset(&mData,0,sizeof(MoverInitData));
	
	strncpy(mData.pilotFileName,mechData->getPilot()->getFileName().c_str(),49);
	strcpy(mData.brainFileName,"pbrain");
	mc2::fmt::to_buf(mData.csvFileName, "{}", std::filesystem::path(mechData->getFileName()).stem().string());	// a cut copy had no end mark
	
	mData.rosterIndex = 255;
	mData.objNumber = mechData->getFitID();
	mData.controlType = moveSpec->controlType;
	mData.controlDataType = moveSpec->controlDataType;
	mData.variant = moveSpec->variant;
	mData.position.x = moveSpec->position.x;
	mData.position.y = moveSpec->position.y; 
	mData.position.z = moveSpec->position.z; 
	mData.rotation = moveSpec->rotation;
	mData.teamID = moveSpec->teamID;
	mData.commanderID = moveSpec->commanderID;
	mData.baseColor = moveSpec->baseColor;
	mData.highlightColor1 = moveSpec->highlightColor1;
	mData.highlightColor2 = moveSpec->highlightColor2;
	mData.gestureID = 2;
	mData.active = true;
	mData.exists = true;
	mData.icon = 0;
	mData.capturable = false;
	mData.overrideLoadedPilot = moveSpec->overrideLoadedPilot;
	mData.gunnerySkill = moveSpec->gunnerySkill;
	mData.pilotingSkill = moveSpec->pilotingSkill;
	memcpy(mData.specialtySkills,moveSpec->specialtySkills,sizeof(bool) * NUM_SPECIALTY_SKILLS);

	long moverHandle = addMover(&mData);
	if (moverHandle <= 0)
		return moverHandle;

	MoverPtr mMech = static_cast<MoverPtr>(ObjectManager->get(moverHandle));
	// BATTLEMECH-RESET-KIND-GUARD-1: the customization below (variantName strcpy +
	// resetComponents) is BattleMech-ONLY. A non-BattleMech deployable
	// (GroundVehicle / Elemental — valid MC2X content, e.g. a salvaged Repair Truck
	// fielded via the cheat-mode lance) was only soft-STOP'd here and fell through to
	// a BattleMech downcast: variantName written to the wrong offset, then
	// resetComponents -> calcMaxTargetDamage -> null call / crash. The mover is
	// already fully created+initialised by addMover() above (vehicles via CSV), so
	// return its handle and skip the mech-only step. Uses the runtime object-class
	// discriminator (NOT name/weight). Does not strip or reject the vehicle.
	if (mMech->getObjectClass() != BATTLEMECH)
	{
		return moverHandle;
	}

	mc2::text::copyTruncated( (static_cast<BattleMech*>(mMech))->variantName, mechData->getName().c_str() );
		
	long totalComponents = mechData->getComponentCount();

	long *componentList = nullptr;
	
	if ( totalComponents )
	{
		componentList = static_cast<long *>(std::malloc(sizeof(long) * totalComponents));
	
		long otherCount = totalComponents;
		mechData->getComponents(otherCount, componentList);

		if (otherCount != totalComponents)
			STOP(("Heidi's getComponentCount does not agree with count returned from getComponents"));

	}
	
	
	// BT2018-FIRST-CLASS P7: a package chassis deploys each weapon on the BT mount the mech lab
	// assigned it. Keys go over in weapon order, which is the order resetComponents installs
	// weapons in (component-list order).
	BattleMechPtr bMech = static_cast<BattleMechPtr>(mMech);
	bMech->setPendingPackageMounts({});
	bMech->setPendingArmorAllocation({});
	if ( totalComponents && bMech->isPackageChassis() )
	{
		std::vector<unsigned int> keys(static_cast<size_t>(totalComponents), 0u);
		long keyCount = totalComponents;
		if ( mechData->getPackageMounts(keyCount, keys.data()) == 0 )
		{
			std::vector<unsigned int> weaponKeys;
			for ( long i = 0; i < keyCount; i++ )
			{
				if ( componentList[i] < 0 || componentList[i] >= MasterComponent::numComponents )
					continue;
				const long form = MasterComponent::masterList[componentList[i]].getForm();
				if ( form == COMPONENT_FORM_WEAPON || form == COMPONENT_FORM_WEAPON_ENERGY ||
					 form == COMPONENT_FORM_WEAPON_BALLISTIC || form == COMPONENT_FORM_WEAPON_MISSILE )
					weaponKeys.push_back(keys[i]);
			}
			bMech->setPendingPackageMounts(weaponKeys);
		}
	}

	// MECH-LOCATION-MOUNTS-1: every deployment mounts weapons/ammo where the mech lab placed them.
	std::vector<int> labLocations;
	if ( totalComponents )
	{
		labLocations.assign(static_cast<size_t>(totalComponents), -1);
		long locationCount = totalComponents;
		if ( mechData->getComponentLocations(locationCount, labLocations.data()) != 0 )
			labLocations.clear();
	}
	bMech->setPendingComponentLocations(labLocations);

	if (!MPlayer && mechData->getVariant()->hasExplicitArmor()) {
		const auto allocation = mechData->getVariant()->armorAllocation();
		bMech->setPendingArmorAllocation(allocation);
	}
	const bool loadoutFits = bMech->resetComponents(totalComponents,componentList,mechData->getVariant()->hasExplicitElectronics());
	std::free(componentList);
	bMech->setPendingPackageMounts({});
	bMech->setPendingComponentLocations({});
	bMech->setPendingArmorAllocation({});
	if (!loadoutFits)
	{
		mc2::content::error(mc2::content::Kind::WeaponAmmo, bMech->variantName, "cannot fit authored mech loadout");
		removeMover(bMech);
		return 0;
	}

	return moverHandle;
}


void DEBUGWINS_removeGameObject (GameObjectPtr obj);

long Mission::removeMover (MoverPtr mover) {
	MC2_WORLD_EVENT("remove_mover", mover, 0);

	DEBUGWINS_removeGameObject(static_cast<GameObjectPtr>(mover));
	missionInterface->removeMover(mover);
	if (MPlayer) {
		MPlayer->removeFromLocalMovers(mover);
		MPlayer->removeFromMoverRoster(mover);
	}
	if (mc2::net::active())
		mc2::net::startUnitRemoved(static_cast<std::uint32_t>(mover->getWatchID(false)), mover->isDestroyed() || mover->isDisabled(),
			mover->getPilot() ? mover->getPilot()->numKilled : 0);	// the result box keeps its kills (code/net/match_end.h)
	ObjectManager->freeMover(mover);
	return(0);
}


void Mission::tradeMover (MoverPtr mover, long newTeamID, long newCommanderID, char* pilotFileName, mc2::czstring brainFileName) {
	MC2_WORLD_EVENT("trade_mover", mover, newTeamID);

	missionInterface->removeMover(mover);
	if (MPlayer) {
		MPlayer->removeFromLocalMovers(mover);
		MPlayer->removeFromPlayerMoverRoster(mover);
	}
	if (newCommanderID > -1) 
	{
		LogisticsPilot* lPilot = MPlayer
			? LogisticsData::instance->getPilot(pilotFileName + 4).transform([](auto ref) { return &ref.get(); }).value_or(nullptr)
			: LogisticsData::instance->getPilotByFileName(pilotFileName);
		mover->loadPilot(pilotFileName, brainFileName, lPilot);
	}
	ObjectManager->tradeMover(mover, newTeamID, newCommanderID);
	if (mover->sensorSystem)
		mover->sensorSystem->broken = false;
	if (MPlayer && (newCommanderID > -1)) {
		MPlayer->addToPlayerMoverRoster(newCommanderID, mover);
		if (newCommanderID == MPlayer->commanderID)
			MPlayer->addToLocalMovers(mover);
	}

	if (newCommanderID > -1) 
	{
		missionInterface->addMover(mover);
	}
}


bool Mission::calcComplexDropZones (char* missionName, char dropZoneCID[MAX_MC_PLAYERS]) {

	for (long p = 0; p < MAX_MC_PLAYERS; p++)
		dropZoneCID[p] = -1;

	FullPathFileName missionFileName;
	missionFileName.init(missionPath,missionName,".fit");

	FitIniFile missionFile;
	
	long result = missionFile.open(missionFileName);
	if (result != NO_ERR)
		STOP(("Unable to open Mission File %s",missionFileName));

	/*long maxTeamID = -1;
	long maxCommanderID = -1;
	for (long i = 0; i < MAX_MC_PLAYERS; i++) {
		if (MPlayer->playerInfo[i].team > maxTeamID)
			maxTeamID = MPlayer->playerInfo[i].team;
		if (MPlayer->playerInfo[i].commanderID > maxCommanderID)
			maxCommanderID = MPlayer->playerInfo[i].commanderID;
	}
	*/
	long dropZoneSetup[MAX_MC_PLAYERS] = {-1, -1, -1, -1, -1 ,-1 ,-1 ,-1};
	result = missionFile.seekBlock("Parts");
	gosASSERT(result == NO_ERR);
	result = missionFile.readIdULong("NumParts",numParts);
	gosASSERT(result == NO_ERR);
	if (numParts)
		for (long i = 1; i < static_cast<long>(numParts + 1); i++) {
			char partName[12];
			mc2::fmt::to_buf(partName, "Part{:d}", mc2::fmt::as_i32(i));
			
			result = missionFile.seekBlock(partName);
			gosASSERT(result == NO_ERR);

			char teamID = -1;
			result = missionFile.readIdChar("TeamId", teamID);
			gosASSERT(result == NO_ERR);
			if ((teamID < 0) || (teamID >= MAX_TEAMS))
				STOP(("Mission.calcComplexDropZones: bad teamID"));

			char commanderID = -1;
			result = missionFile.readIdChar("CommanderId", commanderID);
			if (result != NO_ERR) {
				long cID;
				result = missionFile.readIdLong("CommanderId", cID);
				gosASSERT(result == NO_ERR);
				commanderID = static_cast<char>(cID);
			}

			if ((commanderID < 0) || (commanderID >= MAX_MC_PLAYERS))
				STOP(("Mission.calcComplexDropZones: bad commanderID"));
			dropZoneSetup[commanderID] = teamID;
	}

	long teamSize[MAX_TEAMS][2];
	for (auto & teamSizeElem : teamSize) {
		teamSizeElem[0] = 0;
		teamSizeElem[1] = 0;
	}
/*	for (i = 0; i < MAX_MC_PLAYERS; i++)
		if (dropZoneSetup[i] > -1)
			teamSize[dropZoneSetup[i]][0]++;
	for (i = 0; i < MAX_MC_PLAYERS; i++)
		if (MPlayer->playerInfo[i].commanderID > -1)
			teamSize[MPlayer->playerInfo[i].team][1]++;
	for (i = 0; i < MAX_MC_PLAYERS; i++)
		if (teamSize[i][0] != teamSize[i][1])
			return(false);
*/
	for (int i = 0; i < MAX_MC_PLAYERS; i++) {
		long index = RandomNumber(teamSize[MPlayer->playerInfo[i].team][0]--);
		for (long j = 0; j < MAX_MC_PLAYERS; j++)
			if (dropZoneSetup[j] == MPlayer->playerInfo[i].team) {
				if (index == 0) {
					dropZoneSetup[j] = -1;
					dropZoneCID[j] = i;
					break;
				}
				index--;
			}

	}

	missionFile.close();


	return(true);
}


bool IsGateDisabled (int objectWID) {

	if (objectWID < 1)
		return(false);
	GameObjectPtr obj = ObjectManager->getByWatchID(objectWID);
	if (!obj)
		return(false);
	// An actual gate answers first: a destroyed gate no longer blocks, a script-locked closed one always does.
	if (obj->getObjectClass() == GATE) {
		if (obj->isDestroyed())
			return(false);
		if ((static_cast<Gate*>(obj))->lockedClose)
			return(true);
	}
	if (obj->isDisabled())
		return(true);
	if (obj->isBuilding()) {
		GameObjectPtr parent = (static_cast<BuildingPtr>(obj))->getParent();
		if (parent)
			return(parent->isDisabled());
	}
	return(false);
}


bool IsGateOpen (int objectWID) {

	if (!objectWID)
		return(false);
	GameObjectPtr obj = ObjectManager->getByWatchID(objectWID);
	if (!obj)
		return(false);
	if (obj->getObjectClass() == GATE)
		return((static_cast<Gate*>(obj))->opened);
	return(false);
}
