#include "objective_script_bridge.h"
#include "mission_end.h"
#include "autosave.h"
#include <filesystem>
#include "steady_ticks.h"
#include "save_archive.h"
#include "mission_systems.h"
#include "save_staged.h"
#include "save_result.h"
#include "load_undo.h"
#include <chrono>
#include "Platform/FileSystem.hpp"
#include "Platform/NativeFile.hpp"
#include "Platform/Process.hpp"
#include "save_intermediate.h"
#include "save_prizes.h"
#include "../GameOS/gameos/crash_content.h"
#include "../GameOS/gameos/gos_render.h"
#include "../GameOS/gameos/gos_hdri.h"
#include "save_exactness.h"
#include "net/runtime.h"
#include "render_view.h"
#include "saved_objects_check.h"
#include "save_sections.h"
#include "save_stamp.h"
#include "unit_stance.h"
#include "script_reveal.h"
#include "save_identity.h"
#include "../mclib/campaign_mod_catalogue.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include <optional>
#include <random>
#include <span>
#include "combat_clock_archive.h"
#include "save_brain_section.h"
#include "save_fix_section.h"
#include "utils/mc2log.h"
//******************************************************************************************
//	saveload.cpp - This file contains the mission Save Load class code
//		Missions are what scenarios were in MechCommander 1.
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "saveload_internal.h"
#include "logisticsmissioninfo.h"
#include "logistics_save_version.h"
#include "save_layout_guard.h"
#include "mc2fmt.h"
#include "pilot_drive.h"
#include "mission_load_frame.h"
#include "logisticserrors.h"
#include "objective_text.h"
#include "logistics.h"
#include "missionbegin.h"
#include "../GameAdapters/MechRenderAdapter.h"
#include "../GameOS/gameos/gpu_memory_report.h"
#include "../GameOS/include/mc2_mission_scope.h"
extern float MaxExtractUnitDistance;
extern bool GeneralAlarm;
// The mission clocks accumulate float ticks; the legacy "{:f}" text keeps six decimals, which is coarser than one ulp below
// about 8 s, so an early save loaded back a clock one ulp off and every float timer derived from it drifted. Nine significant
// digits round-trip a float exactly and atof reads them back as before (legacy saves load unchanged).
static void writeIdFloatExact (FitIniFilePtr file, std::string_view name, float value)
{
	char line[255];
	mc2::save::exactFloatLine(line, name, value);
	file->write(reinterpret_cast<MemoryPtr>(line), strlen(line));
}
//----------------------------------------------------------------------------------------------------
// Save.
void Part::Save (FitIniFilePtr file, long partNum)
{
	char partId[1024];
	(*std::format_to_n(partId,sizeof(partId) - 1,"Part{:d}", mc2::fmt::as_i32(static_cast<int>(partNum)+1)).out = '\0');

	file->writeBlock(partId);

	file->writeIdLong("ObjectWID",objectWID);
	file->writeIdULong("ObjectNumber", objNumber);
	file->writeIdULong("BaseColor",baseColor);
	file->writeIdULong("HighlightColor1",highlightColor1);
	file->writeIdULong("HighlightColor2",highlightColor2);
	file->writeIdLong("Active",active);
	file->writeIdLong("Exists",exists);
	file->writeIdBoolean("Destroyed",destroyed);
	file->writeIdFloat("PositionX",position.x);
	file->writeIdFloat("PositionY",position.y);
	file->writeIdFloat("PositionZ",position.z);
	file->writeIdFloat("Velocity",velocity);
	file->writeIdFloat("Rotation",rotation);
	file->writeIdLong("GestureId",gestureId);
	file->writeIdChar("Alignment",alignment);
	file->writeIdChar("TeamId",teamId);
	file->writeIdLong("CommanderId",commanderID);
	file->writeIdLong("SquadId",squadId);
	file->writeIdChar("MyIcon",myIcon);
	file->writeIdULong("ControlType",controlType);
	file->writeIdULong("ControlDataType",controlDataType);
	file->writeIdString("ObjectProfile",profileName);
	file->writeIdULong("Pilot",pilot);
	file->writeIdBoolean("Captureable",captureable);
	file->writeIdULong("VariantNum",variantNum);
	if (objectWID && objectWID == mc2::pilot::onlySeatWatchId()) file->writeIdBoolean("PilotSeat",true); // Pilot only: the mech being driven; written only then, so every other save is unchanged
	if (csvFile[0] && objective_script_bridge::missionIsScriptHeld()) file->writeIdString("CSVFile",csvFile); // MC1 csvMover chassis; a quickload needs it to name the stub type
}

// QUICKSAVE-TRACE-1 (field bug 2026-07-18: quickload brought up a DIFFERENT
// mission than the one quicksaved). Always-on, tiny (fires only on explicit
// save/load): append path + current mission to <savePath>/saveload_trace.log
// so a bad slot/ordering is diagnosable after the fact.
// file and missionFile may be null when no path/mission is available.
static void saveloadTrace(mc2::czstring op, mc2::czstring file, mc2::czstring missionFile)
{
    crashbundle_save_point(op, file ? file : "");
    MC2_LOG(Io, Info, "[SAVELOAD] op={} file={} mission={}",
            op, file ? file : "(null)", missionFile ? missionFile : "(null)");
}

// FIX1: script music view, failed-jump backoffs and the path queue, as values (save_fix_section.h).
static mc2::save::Bytes captureFixSection()
{
	mc2::save::FixSection fix;
	long musicId = -1;
	double remaining = 0.0;
	bool loops = false;
	soundSystem->getScriptMusicState(musicId, remaining, loops);
	fix.music = {static_cast<std::int32_t>(musicId), remaining, loops};
	auto slotOf = [](const MechWarrior* pilot) -> std::optional<std::uint32_t> {
		for (std::uint32_t i = 0; i < MAX_WARRIORS; ++i)
			if (MechWarrior::warriorList[i] == pilot)
				return i;
		return std::nullopt;
	};
	for (std::uint32_t i = 0; i < MAX_WARRIORS; ++i) {
		MechWarrior* w = MechWarrior::warriorList[i];
				if (const auto b = (w && w->isUsed()) ? w->getJumpBackoff() : std::nullopt)
			fix.backoffs.push_back({i, b->goalR, b->goalC, b->age});
	}
	if (PathManager) {
		for (PathQueueRecPtr rec = PathManager->queueFront; rec; rec = rec->next) {
			const auto slot = slotOf(rec->pilot);
			if (slot)
				fix.paths.push_back({*slot, static_cast<std::int32_t>(rec->num), static_cast<std::int32_t>(rec->selectionIndex), static_cast<std::uint32_t>(rec->moveParams)});
		}
	}
	return mc2::save::encodeFixSection(std::move(fix));
}

// FitIniFile::create wrote the FITini header twice (open and create both ran afterOpen); open() writes one, the pinned save bytes keep the second, and the name keeps its case.
static long createSaveFit( FitIniFile& file, const char* name )
{
	const long result = file.open( name, CREATE, 50, true );
	if ( result != NO_ERR )
		return result;
	static const char header[] = "FITini \r\n";
	file.write( reinterpret_cast<MemoryPtr>( const_cast<char*>( header ) ), sizeof( header ) - 1 );
	return NO_ERR;
}

SaveResult Mission::save (mc2::czstring saveFileName)
{
	return saveWritten(saveFileName, true);
}

// interactive = false writes the file and nothing else: the mouse, the progress timer, the sound and the chat belong to the caller
// (a quick load writes its undo file inside its own loading state).
SaveResult Mission::saveWritten (mc2::czstring saveFileName, bool interactive)
{
	if (mc2::net::active()) return SaveResult::notInNetGame;
	// The sound stays as it was; the sentence tells the player why, the log keeps it.
	auto announceSaveFailure = [this, interactive](SaveResult result) {
		if (interactive)
			soundSystem->playDigitalSample(INVALID_GUI);
		const std::string text(saveFailureText(result));
		if (text.empty())
			return;
		MC2_LOG(Io, Warn, "save: {}", text);
		if (interactive && missionInterface)
			missionInterface->getControlGui()->setChatText("", text.c_str(), 0, 0xffffffff);
	};
	if (!*saveFileName) {
		announceSaveFailure(SaveResult::noName);
		return SaveResult::noName;
	}
	const auto saveStart = std::chrono::steady_clock::now();
	struct SimulationPhase {
		bool previous = simPresentationPass;
		SimulationPhase() { simPresentationPass = false; }
		~SimulationPhase() { simPresentationPass = previous; }
	} simulationPhase;
	const graphics::HangLoadScope saveLoad;	// a slow write inside an ordinary frame is no hang
	saveloadTrace("save", saveFileName, missionFileName);
	// The room that matters is the volume the save is written to, which need not be the install's.
	char currentPath[1024];
	gos_GetCurrentPath( currentPath, 1023 );
	std::string saveDir = std::filesystem::path( saveFileName ).parent_path().string();
	__int64 driveSpace = gos_GetDriveFreeSpace(saveDir.empty() ? currentPath : saveDir.data());
	if (driveSpace < (5 * 1024 * 1024))
	{
		announceSaveFailure(SaveResult::noRoom);
		saveloadTrace("save_ABORT_diskspace", saveFileName, missionFileName);
		return SaveResult::noRoom;
	}

	DWORD oldXLoc = LoadScreen::xProgressLoc;
	DWORD oldYLoc = LoadScreen::yProgressLoc;
	bool turnOffAsyncMouse = mc2UseAsyncMouse;
	if (interactive) {
		userInput->mouseOff();
		LoadScreen::xProgressLoc = 0;
		LoadScreen::yProgressLoc = 0;
		if ( !mc2UseAsyncMouse )
			MouseTimerInit();
		mc2UseAsyncMouse = true;
		AsynFunc = ProgressTimer;
	}

	const std::string campaignName = LogisticsData::instance->getCampaignName();
	const char *cmpName = campaignName.c_str();

	// The packets go to a sibling scratch file and replace the previous save only when every write and the close took (File::writeFailed latches
	// them all, the seek table included); a failed quicksave leaves the old file untouched and no scratch behind.
	PacketFile saveFile;
	bool encodeFailed = false;
	const bool saved = mc2::saveStaged( saveFileName,
	[&]( const auto& scratch ) { return NO_ERR == saveFile.createWithCase( scratch.c_str() ); },
	[&]() -> long {
	loadProgress = 1.0f;

	// MOVE's count-only writer includes the map's door packets. A fixed 20000
	// slots cannot hold a big map plus its objects and pilot records.
	saveFile.reserve(std::max(20000L, MOVE_saveData(nullptr, 0) + ObjectManager->getMaxObjects() +
		MAX_WARRIORS + MAX_TEAMS + MAX_COMMANDERS + 32));
	DWORD currentPacket = 0;

	saveFile.writePacket(currentPacket,reinterpret_cast<MemoryPtr>(const_cast<char*>(mc2::save::saveStampV2)),sizeof(mc2::save::saveStampV2),STORAGE_TYPE_RAW);
	currentPacket++;

	saveFile.writePacket(currentPacket,reinterpret_cast<MemoryPtr>(const_cast<char*>(cmpName)),strlen(cmpName)+1, STORAGE_TYPE_RAW);
	currentPacket++;

	loadProgress = 3.0f;

	const std::string tmpName = std::string(saveFile.getFilename()) + ".fti";
	FitIniFile tempFile;
	const auto ftiBytes = mc2::writeIntermediate( tmpName,
		[&] { return NO_ERR == createSaveFit(tempFile, tmpName.c_str()); },
		[&] {
	if (eye)
		eye->save( &tempFile );

	loadProgress = 5.0f;

	if (land)
		land->save( &tempFile );

	loadProgress = 25.0f;

	tempFile.writeBlock( "MissionSettings" );
	tempFile.writeIdString( "MissionName"						, missionFileName);
	tempFile.writeIdFloat( "TimeLimit"							, m_timeLimit );
	// A purchase still waiting for placement is saved as not yet bought: the reload has no placement in progress to spend it on.
	const mc2::PendingSupport pending = missionInterface ? missionInterface->getControlGui()->pendingSupport( missionInterface->homeVtolActive() ) : mc2::PendingSupport{};
	mc2::StrikeCounts savedStrikes = LogisticsData::instance->strikes;
	if ( pending.strikeButton >= 0 )
		++savedStrikes.left[pending.strikeButton];
	tempFile.writeIdLong( "ResourcePoints"						, LogisticsData::instance->getResourcePoints() + pending.points );
	tempFile.writeIdUChar( "scenarioTuneNum"					, missionTuneNum );
	savedStrikes.save([&](const char* key, long n) { tempFile.writeIdLong(key, n); });

	tempFile.writeIdLong("OperationId"							, operationId);
	tempFile.writeIdLong("MissionId"							, missionId);
	tempFile.writeIdLong("ABLScriptHandle"						, missionBrain ? missionBrain->getRealId() : -1);
	tempFile.writeIdBoolean("Active"							, active);
	writeIdFloatExact(&tempFile, "ActualTime", actualTime);
	writeIdFloatExact(&tempFile, "RunningTime", runningTime);
	writeIdFloatExact(&tempFile, "ScenarioTime", scenarioTime);
	tempFile.writeIdFloat("DropZoneX"							, dropZone.x);
	tempFile.writeIdFloat("DropZoneY"							, dropZone.y);
	tempFile.writeIdFloat("DropZoneZ"							, dropZone.z);

	// Script-visible state a resumed mission continues from: the alarm, the native mission values and the eight scenario timers.
	// A save without these keys (older builds) leaves the live values as the load found them.
	{
		std::vector<Timer::State> timerStates;
		if (timerManager)
			for (int id = SCENARIO_TIMER_1; id <= SCENARIO_TIMER_8; ++id)
				timerStates.push_back(timerManager->getTimer(id)->snapshot());
		mc2::save::writeScriptState<FitIniFile, Timer::State>(tempFile, GeneralAlarm, std::span<const float>(globalMissionValues, MAX_GLOBAL_MISSION_VALUES), timerStates);
	}

	tempFile.writeBlock("Parts");
	tempFile.writeIdULong("NumParts",numParts);
	tempFile.writeIdULong("PartsFormat",mc2::save::kPartsFormatCurrent);

	// parts[] is 1-based (parts[0] is the NULL id) and Mission::loadParts reads Part1..PartN into parts[1..N], so write parts[1..N]
	// as Part1..PartN; the old 0..N-1 loop saved the blank slot as Part1 and dropped the last part, shifting every WID on a reload.
	for (long i=1;i<=numParts;i++)
		parts[i].Save(&tempFile,i-1);

	loadProgress = 35.0f;

	missionInterface->Save( &tempFile );

	loadProgress = 40.0f;

	if (weather)
		weather->save( &tempFile );

	loadProgress = 43.0f;

	tempFile.writeBlock("TheSky");
	tempFile.writeIdLong("SkyNumber"							, theSkyNumber);
	
	Team::home->objectives.Save( &tempFile );
	mc2::save::writePrizes(tempFile, *ObjectManager);
	const auto mod = PlayerFrontEnd::activeModId();
	if (mod == "mw4_campaign" || mod == "mw4_battles")
		fieldGuide.save(tempFile);

	loadProgress = 50.0f;

	tempFile.writeBlock( "Script" );
	tempFile.writeIdString( "ScenarioScript"					, missionScriptName );
		},
		[&] { tempFile.close(); return !tempFile.writeFailed(); } );
	if ( !ftiBytes )
		return 1;

	saveFile.writePacket(currentPacket,const_cast<MemoryPtr>(ftiBytes->data()),static_cast<unsigned int>(ftiBytes->size()),STORAGE_TYPE_ZLIB);
	currentPacket++;
	mc2::save::CombatClockValue savedClock{combatClock.ticks, combatClock.frac};
	mc2::save::Archive clockArchive;
	savedClock.serialize(clockArchive);
	if (!clockArchive.good()) { encodeFailed = true; return 1; }
	saveFile.writePacket(currentPacket++, const_cast<MemoryPtr>(clockArchive.bytes().data()),
		static_cast<unsigned int>(clockArchive.bytes().size()), STORAGE_TYPE_RAW);

	currentPacket += MOVE_saveData(&saveFile, currentPacket, {.cells = true, .areas = true, .doors = true, .links = true});

	loadProgress = 75.0f;

	const std::string ablName = std::string(saveFile.getFilename()) + ".abl";
	ABLFile ablFile;
	const auto ablBytes = mc2::writeIntermediate( ablName,
		[&] { return ABL_NO_ERR == ablFile.create(ablName.c_str()); },
		[&] { ABLi_saveEnvironment( &ablFile, true ); },
		[&] { return 0 == ablFile.close(); } );
	if ( !ablBytes )
		return 1;

	saveFile.writePacket(currentPacket,const_cast<MemoryPtr>(ablBytes->data()),static_cast<unsigned int>(ablBytes->size()),STORAGE_TYPE_ZLIB);
	currentPacket++;

	loadProgress = 80.0f;

	currentPacket = MechWarrior::Save( &saveFile, currentPacket );

	loadProgress = 85.0f;

	currentPacket = Team::Save( &saveFile, currentPacket );

	currentPacket = ObjectManager->Save( &saveFile, currentPacket );

	loadProgress = 95.0f;

	currentPacket = Commander::Save( &saveFile, currentPacket );

	FitIniFile tmpSaveFile;
	// SAVE-SPECIAL-AREA-STRIDE-1216 (Fable M2): a refused logistics save (invalid career, write error) fails the quicksave, so
	// saveStaged keeps the previous save instead of embedding a career-less FIT.
	long logisticsResult = 0;
	const auto logBytes = mc2::writeIntermediate( tmpName,
		[&] { return NO_ERR == createSaveFit(tmpSaveFile, tmpName.c_str()); },
		[&] {
			struct SavingFlag { SavingFlag() { mc2::rules::g_savingMission = true; } ~SavingFlag() { mc2::rules::g_savingMission = false; } } savingFlag;
			logisticsResult = LogisticsData::instance->save(tmpSaveFile);
		},
		[&] { tmpSaveFile.close(); return !tmpSaveFile.writeFailed() && logisticsResult == 0; } );
	if ( !logBytes )
		return logisticsResult != 0 ? logisticsResult : 1;

	loadProgress = 99.0f;

	saveFile.writePacket(currentPacket,const_cast<MemoryPtr>(logBytes->data()),static_cast<unsigned int>(logBytes->size()),STORAGE_TYPE_ZLIB);
	currentPacket++;

	long currentMissionNum = LogisticsData::instance->getCurrentMissionNum();
	saveFile.writePacket(currentPacket,reinterpret_cast<MemoryPtr>(&currentMissionNum),4,STORAGE_TYPE_RAW);
	currentPacket++;

	saveFile.writePacket(currentPacket,reinterpret_cast<MemoryPtr>(const_cast<char*>("END")),4,STORAGE_TYPE_RAW);
	currentPacket++;

    // Save v2: the versioned section container follows the unchanged legacy END packet (save_sections.h).
    mc2::save::SectionContainer sections;
    sections.add(mc2::save::tagCommander, 1, true, {});
    sections.add(mc2::save::tagTeam, 1, true, {});
    sections.add(mc2::save::tagObjectManager, 1, true, {});
    sections.add(mc2::save::tagWatchList, 1, true, {});
    sections.add(mc2::save::tagMapCells, 1, true, {});
    sections.add(mc2::save::tagMapAreas, 1, true, {});
    sections.add(mc2::save::tagMapDoors, 1, true, {});
    sections.add(mc2::save::tagDoorLinks, 1, true, {});
    sections.add(mc2::save::tagObjectSlots, mc2::save::objectSlotsVersion, true, {});
    sections.add(mc2::save::tagWarriorStatic, 1, true, {});
    sections.add(mc2::save::tagWarrior, mc2::save::warriorRecordVersion, true, {});
    sections.add(mc2::save::tagAblEnvironment, 1, true, {});
    {
        auto handles = [](auto slots) {
            std::vector<std::uint32_t> result;
            result.reserve(slots.size());
            for (auto* mover : slots) result.push_back(ObjectManager->getHandle(mover));
            return result;
        };
        mc2::save::SavedMoverLists lists{
            handles(std::span(ObjectManager->mechs, ObjectManager->maxMechs)),
            handles(std::span(ObjectManager->vehicles, ObjectManager->maxVehicles)),
            handles(std::span(ObjectManager->moverList, ObjectManager->getNumMovers())),
            handles(std::span(ObjectManager->goodMoverList, ObjectManager->numGoodMovers)),
            handles(std::span(ObjectManager->badMoverList, static_cast<std::int32_t>(ObjectManager->numBadMovers))), static_cast<std::int32_t>(turn)};
        mc2::save::Archive archive;
        lists.serialize(archive);
        if (!archive.good()) { encodeFailed = true; return 1; }
        sections.add(mc2::save::tagWorld, 2, true, archive.bytes());
    }
    sections.add(mc2::save::tagAnimation, 5, true, ObjectManager->saveAnimationState());
    for (auto* mech : std::span(ObjectManager->mechs, ObjectManager->maxMechs)) {
        if (!mech || !mech->getExists() || !mech->getAppearance()) continue;
        const auto animation = mech->getAppearance()->simulationAnimation();
        if (animation && (animation->nodeUsed.size() > 10 || animation->nodeRecycle.size() > 10)) {
            sections.add(mc2::save::tagWeaponNodes, 1, true, {});
            break;
        }
    }
    {
        mc2::save::Archive orders;
        orders.sectionVersion = 2;
        orderIngress.queue().serialize(orders);
        if (!orders.good()) { encodeFailed = true; return 1; }
        sections.add(mc2::save::tagOrders, 2, true, orders.bytes());
    }
    if (auto brain = mc2::save::saveBrainSection(); !brain.empty())
        sections.add(mc2::save::tagBrain, mc2::save::brainSectionVersion, false, std::move(brain));
    if (auto techBrain = mc2::save::saveTechBrainSection(); !techBrain.empty())
        sections.add(mc2::save::tagTechBrain, mc2::save::techBrainSectionVersion, false, std::move(techBrain));
    mc2::systems::writeBlocks(sections, mc2::systems::all());
    if (auto triggers = Mover::triggerAreaMgr ? Mover::triggerAreaMgr->saveSection() : mc2::save::Bytes{}; !triggers.empty())
        sections.add(mc2::save::tagTriggerAreas, TriggerAreaManager::kSectionVersion, false, std::move(triggers));
    {
        static_assert(mc2::save::markIdentified == 1 && mc2::save::markSalvaged == 2, "Mover::saveMarkBits uses these bit values");
        std::vector<mc2::save::UnitMark> marks;
        for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
            auto* mover = ObjectManager->moverList[i];
            if (!mover) continue;
            auto bits = mover->saveMarkBits();
            // Own units are always shown as models (visual override), so only a unit of another team carries "identified".
            if (mover->getTeamId() == Team::home->getId()) bits &= static_cast<unsigned char>(~mc2::save::markIdentified);
            if (bits) marks.push_back({static_cast<std::uint32_t>(ObjectManager->getHandle(mover)), bits});
        }
        if (auto bytes = mc2::save::encodeUnitMarks(std::move(marks)); !bytes.empty())
            sections.add(mc2::save::tagUnitMarks, mc2::save::unitMarksVersion, false, std::move(bytes));
    }
    if (auto fix = captureFixSection(); !fix.empty())
        sections.add(mc2::save::tagFix, mc2::save::fixSectionVersion, false, std::move(fix));
    mc2::save::Bytes container;
    std::string why;
    if (!mc2::save::encodeSections(sections, container, &why)) { MC2_LOG(Io, Error, "save: section container failed: {}", why); encodeFailed = true; return 1; }
    saveFile.writePacket(currentPacket, container.data(), static_cast<unsigned int>(container.size()), STORAGE_TYPE_ZLIB);
    ++currentPacket;
	return 0;
	},
	[&]() { saveFile.close(); return !saveFile.writeFailed(); },
	[]( const auto& from, const auto& to ) { return mc2::platform::ReplaceNativeFile( from, to ); },
	[]( const auto& scratch ) { mc2::platform::RemovePath( scratch.c_str() ); } );
	const SaveResult outcome = saved ? SaveResult::written : encodeFailed ? SaveResult::encodeFailed : SaveResult::writeFailed;
	if ( !saved )
		announceSaveFailure(outcome);
	else
	{
		saveloadTrace("save_done", saveFileName, missionFileName);
		std::error_code sizeError;
		const auto bytes = std::filesystem::file_size( std::filesystem::path( saveFileName ), sizeError );
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - saveStart ).count();
		MC2_LOG(Io, Info, "save: written in {} ms, {} bytes, {}", static_cast<long long>(ms),
			sizeError ? -1LL : static_cast<long long>(bytes), std::filesystem::path( saveFileName ).filename().string());
	}

	if (interactive) {
		while (mc2IsInMouseTimer)
			;

		mc2IsInDisplayBackBuffer = true;

		AsynFunc = nullptr;
		mc2UseAsyncMouse = turnOffAsyncMouse;
		if ( !mc2UseAsyncMouse)
			MouseTimerKill();

		mc2IsInDisplayBackBuffer = false;

		LoadScreen::xProgressLoc = oldXLoc;
		LoadScreen::yProgressLoc = oldYLoc;

		userInput->mouseOn();
	}
	return outcome;
}

//----------------------------------------------------------------------------------------------------
// Load.
void Part::Load (FitIniFilePtr file, long partNum)
{
	char partId[1024];
	(*std::format_to_n(partId,sizeof(partId) - 1,"Part{:d}", mc2::fmt::as_i32(static_cast<int>(partNum))).out = '\0');

	long result = file->seekBlock(partId);
	if (result != NO_ERR)
		STOP(("Part Number %d missing from In-Mission Save",partNum));

	const char *key = "ObjectWID";
	result = file->readIdInt(key, objectWID);
	if (result != NO_ERR)
		STOP(("Part %d ObjectWID missing from In-Mission Save",partNum));

	result = file->readIdULong("ObjectNumber", objNumber);
	if (result != NO_ERR)
		STOP(("Part %d ObjectNumber missing from In-Mission Save",partNum));

	result = file->readIdULong("BaseColor",baseColor);
	if (result != NO_ERR)
		STOP(("Part %d BaseColor missing from In-Mission Save",partNum));

	result = file->readIdULong("HighlightColor1",highlightColor1);
	if (result != NO_ERR)
		STOP(("Part %d HighlightColor1 missing from In-Mission Save",partNum));

	result = file->readIdULong("HighlightColor2",highlightColor2);
	if (result != NO_ERR)
		STOP(("Part %d HighlightColor2 missing from In-Mission Save",partNum));

	result = file->readIdLong("Active",active);
	if (result != NO_ERR)
		STOP(("Part %d Active missing from In-Mission Save",partNum));

	result = file->readIdLong("Exists",exists);
	if (result != NO_ERR)
		STOP(("Part %d Exists missing from In-Mission Save",partNum));

	result = file->readIdBoolean("Destroyed",destroyed);
	if (result != NO_ERR)
		STOP(("Part %d Destroyed missing from In-Mission Save",partNum));

	result = file->readIdFloat("PositionX",position.x);
	if (result != NO_ERR)
		STOP(("Part %d PositionX missing from In-Mission Save",partNum));

	result = file->readIdFloat("PositionY",position.y);
	if (result != NO_ERR)
		STOP(("Part %d PositionY missing from In-Mission Save",partNum));

	result = file->readIdFloat("PositionZ",position.z);
	if (result != NO_ERR)
		STOP(("Part %d PositionZ missing from In-Mission Save",partNum));

	result = file->readIdFloat("Velocity",velocity);
	if (result != NO_ERR)
		STOP(("Part %d Velocity missing from In-Mission Save",partNum));

	result = file->readIdFloat("Rotation",rotation);
	if (result != NO_ERR)
		STOP(("Part %d Rotation missing from In-Mission Save",partNum));

	result = file->readIdULong("GestureId",gestureId);
	if (result != NO_ERR)
		STOP(("Part %d Rotation missing from In-Mission Save",partNum));

	result = file->readIdChar("Alignment",alignment);
	if (result != NO_ERR)
		STOP(("Part %d Alignment missing from In-Mission Save",partNum));

	result = file->readIdChar("TeamId",teamId);
	if (result != NO_ERR)
		STOP(("Part %d TeamId missing from In-Mission Save",partNum));

	result = file->readIdLong("CommanderId",commanderID);
	if (result != NO_ERR)
		STOP(("Part %d CommanderId missing from In-Mission Save",partNum));

	result = file->readIdInt("SquadId",squadId);
	if (result != NO_ERR)
		STOP(("Part %d SquadId missing from In-Mission Save",partNum));

	result = file->readIdChar("MyIcon",myIcon);
	if (result != NO_ERR)
		STOP(("Part %d MyIcon missing from In-Mission Save",partNum));

	result = file->readIdULong("ControlType",controlType);
	if (result != NO_ERR)
		STOP(("Part %d ControlType missing from In-Mission Save",partNum));

	result = file->readIdULong("ControlDataType",controlDataType);
	if (result != NO_ERR)
		STOP(("Part %d ControlDataType missing from In-Mission Save",partNum));

	result = file->readIdString("ProfileName",profileName,8);
	if (result != NO_ERR)
		STOP(("Part %d ProfileName missing from In-Mission Save",partNum));

	result = file->readIdULong("Pilot",pilot);
	if (result != NO_ERR)
		STOP(("Part %d Pilot missing from In-Mission Save",partNum));

	result = file->readIdBoolean("Captureable",captureable);
	if (result != NO_ERR)
		STOP(("Part %d Captureable missing from In-Mission Save",partNum));

	result = file->readIdULong("VariantNum",variantNum);
	if (result != NO_ERR)
		STOP(("Part %d VeriantNum missing from In-Mission Save",partNum));

}


// Trace the load, silence the mouse and start the loading-screen timer.
void Mission::loadPrologue(MissionLoadFrame& f) {
	auto& loadFileName = f.loadFileName; auto& oldXLoc = f.oldXLoc; auto& oldYLoc = f.oldYLoc;
	auto& turnOffAsyncMouse = f.turnOffAsyncMouse;
	saveloadTrace("load_begin_currentMission", loadFileName, missionFileName);
	extern int g_lightProbeSetupPath; g_lightProbeSetupPath = 2; // [GPUPROPS v1]
	userInput->mouseOff();
	loadProgress = 0.0f;

	oldXLoc = LoadScreen::xProgressLoc;
	oldYLoc = LoadScreen::yProgressLoc;

	LoadScreen::xProgressLoc = 0;
	LoadScreen::yProgressLoc = 0;

	turnOffAsyncMouse = mc2UseAsyncMouse;
	if ( !mc2UseAsyncMouse )
		MouseTimerInit();
	mc2UseAsyncMouse = true;			
	AsynFunc = ProgressTimer;
}

// The campaign a save names must still load: probe the logistics packet, parsed in memory, before the running mission is torn down.
static bool savedCampaignLoads(PacketFile& loadFile, int packet, long& savedAi) {
	savedAi = mc2::rules::current().ai;   // a save that never recorded the AI mode keeps the running one
	missingPackName().clear();
	const auto bytes = mc2::readWholePacket(loadFile, packet, mc2::save::maxFileBytes);
	if (!bytes)
		return false;
	FitIniFile logisticsFile;
	if (logisticsFile.open(reinterpret_cast<const char*>(bytes->data()), static_cast<int>(bytes->size())) != NO_ERR)
		return false;
	// An oversized roster count refuses the load before the running mission is torn down (LogisticsData::validateCampaignSave rule).
	const bool countsOk = mc2::logistics_save::completeSave(logisticsFile) && mc2::logistics_save::savedCountsValid(logisticsFile);
	// An owned mech of an uninstalled pack refuses the load here too, before the running mission is torn down; the sentence names the folder.
	if (countsOk) {
		auto missing = mc2::logistics_save::missingSavedPack(logisticsFile, [](FitIniFile& block) { return objective_text::readPlain(block, "PurchasePack"); });
		if (!missing.empty()) {
			MC2_LOG(Io, Error, "in-mission save: the save owns mechs of pack '{}', which is not installed; the load is refused, the save is unchanged", missing);
			missingPackName() = std::move(missing);
			logisticsFile.close();
			return false;
		}
	}
	LogisticsMissionInfo probe;
	const bool ok = countsOk && probe.load(logisticsFile).has_value();
	if (ok && probe.rulesHadAi()) savedAi = probe.getRules().ai;
	logisticsFile.close();
	return ok;
}

// The ABL packet follows the mission .fti, the combat clock and the move maps (MOVE_saveData, read back by MOVE_readData): the
// mission map's 4 packets, three global maps and two special-area packets. A global map is 10 count packets, the area map, the
// areas, one door-info packet per area with doors (counted by size up to numDoorInfos), the doors and two link packets per door.
// nullopt when the layout does not add up; loadMissionScript checks the index it reaches against this one.
static std::optional<long> savedScriptPacket(PacketFile& file) {
	long p = 4;
	if (file.seekPacket(p) != NO_ERR || file.getPacketSize() <= 0)
		return std::nullopt;
	p += 4;
	auto readCount = [&](long packet, int32_t& value) {
		return file.seekPacket(packet) == NO_ERR && file.getPacketSize() == static_cast<int>(sizeof(value)) &&
			file.readPacket(packet, reinterpret_cast<MemoryPtr>(&value)) == static_cast<int>(sizeof(value));
	};
	for (int map = 0; map < 3; ++map) {
		int32_t numDoors = 0;
		int32_t numDoorInfos = 0;
		if (!readCount(p + 7, numDoors) || !readCount(p + 8, numDoorInfos) || numDoors < 0 || numDoorInfos < 0)
			return std::nullopt;
		p += 12;
		for (long infos = 0; infos < numDoorInfos; ++p) {
			if (p >= file.getNumPackets() || file.seekPacket(p) != NO_ERR)
				return std::nullopt;
			const long size = file.getPacketSize();
			if (size <= 0 || size % static_cast<long>(sizeof(DoorInfo)) != 0)
				return std::nullopt;
			infos += size / static_cast<long>(sizeof(DoorInfo));
		}
		p += 1 + (static_cast<long>(numDoors) + NUM_DOOR_OFFSETS) * 2;
		if (p >= file.getNumPackets())
			return std::nullopt;
	}
	return p + 2;
}

// The last staging failed on the temp file while every packet read whole: the message says so instead of "incompatible".
static bool s_stagingIoFailed = false;

// Read and check every packet the load needs as text before the running mission is torn down: the mission .fti and the campaign
// FIT (parsed in memory later) and the ABL environment (its reader takes a file name, so its scratch file is written and read back).
static bool stageLoadPackets(MissionLoadFrame& f, const mc2::IntermediateHooks& hooks = {}) {
	f.scriptPacket = savedScriptPacket(f.loadFile);
	f.logisticsPacket = f.saveV2 ? std::optional<long>(static_cast<long>(f.sectionsPacket) - 3) : mc2::savedLogisticsPacket(f.loadFile);
	// A shared temp folder (Linux /tmp) must not offer a name another user can guess: a random part joins the process and time.
	std::random_device entropy;
	(*std::format_to_n(f.tmpString, sizeof(f.tmpString) - 1, "mc2load-{:d}-{:d}-{:08x}{:08x}", mc2::fmt::as_i32(mc2::platform::ProcessId()),
		mc2::fmt::as_i32(mc2::time::ticks32()), static_cast<unsigned>(entropy()), static_cast<unsigned>(entropy())).out = '\0');
	// The scratch lives in the user's temp folder, not beside the saves: a save folder that is read-only still loads.
	std::error_code tempEc;
	std::string scratchDir = std::filesystem::temp_directory_path(tempEc).string();
	if (tempEc || scratchDir.empty())
		scratchDir = savePath;
	else if (scratchDir.back() != '/' && scratchDir.back() != '\\')
		scratchDir += static_cast<char>(std::filesystem::path::preferred_separator);
	f.scriptScratch.init(scratchDir.c_str(), f.tmpString, ".abl", true);
	s_stagingIoFailed = false;
	auto staged = f.scriptPacket && f.logisticsPacket
		? mc2::stageLoadPackets(f.loadFile, {2, *f.scriptPacket, *f.logisticsPacket}, static_cast<const char*>(f.scriptScratch),
			mc2::save::maxFileBytes, hooks)
		: std::nullopt;
	if (!staged && f.scriptPacket && f.logisticsPacket) {
		// Content that reads whole but could not be staged is a local I/O failure, not an incompatible save.
		s_stagingIoFailed = mc2::readWholePacket(f.loadFile, 2, mc2::save::maxFileBytes) &&
			mc2::readWholePacket(f.loadFile, *f.scriptPacket, mc2::save::maxFileBytes) &&
			mc2::readWholePacket(f.loadFile, *f.logisticsPacket, mc2::save::maxFileBytes);
		if (s_stagingIoFailed && scratchDir != savePath) {
			f.scriptScratch.init(savePath, f.tmpString, ".abl", true);
			staged = mc2::stageLoadPackets(f.loadFile, {2, *f.scriptPacket, *f.logisticsPacket},
				static_cast<const char*>(f.scriptScratch), mc2::save::maxFileBytes, hooks);
			s_stagingIoFailed = !staged;
		}
	}
	if (!staged) {
		MC2_LOG(Io, Warn, "save: a packet the load needs (mission, script {} or campaign {}) is missing, short or could not be staged; the load is refused",
			f.scriptPacket.value_or(-1), f.logisticsPacket.value_or(-1));
		return false;
	}
	// A custom variant naming a component the mounted catalogue lacks would fail the campaign load after the teardown: refuse it now.
	FitIniFile logisticsProbe;
	if (logisticsProbe.open(reinterpret_cast<const char*>(staged->logistics.data()), static_cast<int>(staged->logistics.size())) == NO_ERR &&
		!LogisticsData::probeSavedVariants(logisticsProbe)) {
		MC2_LOG(Io, Warn, "save: a saved custom variant does not fit the mounted equipment catalogue; the load is refused and the running mission stays");
		return false;
	}
	f.missionText = std::move(staged->mission);
	f.logisticsText = std::move(staged->logistics);
	return true;
}

// A packet's text, empty when it cannot be read.
static std::string savedPacketText(PacketFile& loadFile, int packet) {
	if (packet < 0 || loadFile.seekPacket(packet) != NO_ERR)
		return {};
	const auto size = loadFile.getPacketSize();
	if (size <= 0 || size > static_cast<int>(mc2::save::maxFileBytes))
		return {};
	std::string text(static_cast<size_t>(size), '\0');
	if (loadFile.readPacket(packet, reinterpret_cast<MemoryPtr>(text.data())) != size)
		return {};
	return text;
}

// Open the save packet file and reject a missing file or a wrong version stamp.
bool Mission::openSaveFile(MissionLoadFrame& f) {
	auto& loadFileName = f.loadFileName; auto& loadFile = f.loadFile; auto& result = f.result;
	auto& currentPacket = f.currentPacket;
	result = loadFile.open(loadFileName, READ, 50, true);
	if (result != NO_ERR) {
		f.openFailed = true;
		return true;
	}

	currentPacket = 0;

	char versionCheck[1024]{};
	loadFile.seekPacket(currentPacket);
	const auto versionSize = loadFile.getPacketSize();
	if (versionSize <= 0 || versionSize > sizeof(versionCheck) ||
		loadFile.readPacket(currentPacket, reinterpret_cast<MemoryPtr>(versionCheck)) != versionSize ||
		mc2::save::classifySaveStamp(versionCheck, versionSize, versionStamp) == mc2::save::StampKind::None) {
		mc2::fmt::print_err("[SAVE v1] event=reject reason=version file={}\n", mc2::fmt::safe(loadFileName));
		f.incompatibleSave = true;
		return true;
	}
	f.saveV2 = mc2::save::classifySaveStamp(versionCheck, versionSize, versionStamp) == mc2::save::StampKind::V2;
	if (f.saveV2) {
		// Validate the section container before the running mission is torn down: the last written packet, right after END.
		const int last = mc2::save::lastSavedPacket(loadFile);
		std::string why;
		// Layout tail: logistics, currentMissionNum (4 bytes), END, sections. loadLogistics expects sections at END + 1; a file whose tail
		// does not look like that is refused here, before teardown, instead of loading partially with default sections.
		if (!mc2::save::v2TailLooksRight(loadFile, last))
			why = "section_position";
		else if (loadFile.seekPacket(last) != NO_ERR || loadFile.getPacketSize() > static_cast<int>(mc2::save::maxFileBytes))
			why = "section_size";
		else {
			mc2::save::Bytes bytes(static_cast<size_t>(loadFile.getPacketSize()));
			if (loadFile.readPacket(last, bytes.data()) != static_cast<int>(bytes.size()))
				why = "section_read";
			else
				mc2::save::decodeSections(bytes, f.sections, &why);
		}
		if (why.empty() && !savedCampaignLoads(loadFile, last - 3, f.savedAi))
		{
			why = "campaign";   // the saved campaign is gone or broken (the probe logs the cause); the running mission stays
			f.campaignRefused = true;
		}
		if (!why.empty()) {
			mc2::fmt::print_err("[SAVE v2] event=reject reason={} file={}\n", why, mc2::fmt::safe(loadFileName));
			f.incompatibleSave = true;
			return true;
		}
		f.sectionsPacket = static_cast<DWORD>(last);
	}
	else {
		// A supported v1 save names its campaign the same way: an owned mech of an uninstalled pack or a broken campaign refuses the load here,
		// before the running mission is torn down. The AI mode stays as v1 loads set it.
		long unusedAi = 0;
		const auto packet = mc2::savedLogisticsPacket(loadFile);
		if (!packet || !savedCampaignLoads(loadFile, static_cast<int>(*packet), unusedAi)) {
			mc2::fmt::print_err("[SAVE v1] event=reject reason=campaign file={}\n", mc2::fmt::safe(loadFileName));
			f.incompatibleSave = f.campaignRefused = true;
			return true;
		}
	}
	{
		// The running mission is the only one a quickload can resume in place: refuse another mission's (or mod's) save before teardown.
		const std::string campaignText = f.saveV2 ? savedPacketText(loadFile, static_cast<int>(f.sectionsPacket) - 3) : std::string{};
		const std::string modNow = PlayerFrontEnd::saveModField(PlayerFrontEnd::activeModId());
		// Match the effective layers written by LogisticsData::save, including campaign-rule add-ons.
		const auto& rules = LogisticsData::instance ? LogisticsData::instance->rules() : mc2::rules::current();
		const std::string depsNow = PlayerFrontEnd::saveModField(mc2::mods::dependencies(
			PlayerFrontEnd::activeModDeps(), rules.mods, mc2::mods::catalogue("mods")));
		const std::string missionText = savedPacketText(loadFile, 2);
		MC2_LOG(Io, Info, "save identity side=saved MissionName=\"{}\" ActiveMod=\"{}\" ModDeps=\"{}\"",
			mc2::save::fitStringValue(missionText, "MissionName").value_or("<missing>"),
			mc2::save::fitStringValue(campaignText, "ActiveMod").value_or("<missing>"),
			mc2::save::fitStringValue(campaignText, "ModDeps").value_or("<missing>"));
		MC2_LOG(Io, Info, "save identity side=running MissionName=\"{}\" ActiveMod=\"{}\" ModDeps=\"{}\"",
			mc2::fmt::safe(missionFileName), modNow, depsNow);
		const std::string careerNow = LogisticsData::instance ? LogisticsData::instance->career.saveName : std::string();
		if (!mc2::save::savedIdentityMatches(missionText, missionFileName, campaignText, modNow, depsNow, careerNow)) {
			mc2::fmt::print_err("[SAVE v2] event=reject reason=other_mission running={} file={}\n", mc2::fmt::safe(missionFileName), mc2::fmt::safe(loadFileName));
			f.incompatibleSave = true;
			f.otherMissionRefused = true;
			return true;
		}
	}
	currentPacket = 2;

	long objectPacket = 0;
	if (const auto why = GameObjectManager::checkSavedObjects(&loadFile, &objectPacket, f.saveV2,
		f.sections.find(mc2::save::tagObjectManager) != nullptr,
		f.sections.find(mc2::save::tagWatchList) != nullptr,
		f.sections.find(mc2::save::tagObjectSlots) != nullptr)) {
		mc2::fmt::print_err("[SAVE v1] event=reject reason={} file={}\n", *why, mc2::fmt::safe(loadFileName));
		f.incompatibleSave = true;
		return true;
	}
	// Commander packets immediately follow the object slots and watch list.
	ObjectManagerData objects{};
	loadFile.seekPacket(objectPacket);
	mc2::save::Bytes objectBytes(loadFile.getPacketSize());
	const bool objectRead = loadFile.readPacket(objectPacket, objectBytes.data()) == objectBytes.size();
	bool objectDecoded = false;
	if (f.sections.find(mc2::save::tagObjectManager))
		objectDecoded = objectRead && mc2::save::decodeTaggedRecord(objectBytes, objects, mc2::save::objectManagerTag);
	else if (objectRead && objectBytes.size() == sizeof(objects)) {
		memcpy(&objects, objectBytes.data(), sizeof(objects));
		objectDecoded = true;
	}
	if (!mc2::save::unitMarksAcceptable(f.sections)) {
		mc2::fmt::print_err("[SAVE v2] event=reject reason=marks_section file={}\n", mc2::fmt::safe(loadFileName));
		f.incompatibleSave = true;
		return true;
	}
	long teamPacket = -1;
	bool warriorsBad = false;
	bool homesValid = objectDecoded && mc2_saved_objects::checkHomes(loadFile, objectPacket,
		objectPacket + objects.maxObjects + 3,
		f.sections.find(mc2::save::tagTeam) != nullptr, f.sections.find(mc2::save::tagCommander) != nullptr, &teamPacket);
	// The warrior packets follow the script packet and end at the team packet: same pre-teardown rule as team and commander.
	if (homesValid) {
		const auto script = savedScriptPacket(loadFile);
		homesValid = script && mc2_saved_objects::checkWarriors(loadFile, *script + 1, teamPacket,
			f.sections.find(mc2::save::tagWarriorStatic) != nullptr, f.sections.find(mc2::save::tagWarrior) != nullptr);
		warriorsBad = !homesValid;
	}
	loadFile.seekPacket(currentPacket);
	if (!homesValid) {
		mc2::fmt::print_err("[SAVE v1] event=reject reason={} file={}\n", warriorsBad ? "warrior_packets" : "home_identity", mc2::fmt::safe(loadFileName));
		f.incompatibleSave = true;
		return true;
	}
	return false;
}

// Tear down the running mission and reset the mech and static-prop batchers.
void Mission::loadDestroyAndRestore() {
	soundSystem->stopSupportSample();
	endMission(MissionEnd::QuickLoad);
	mc2::mission_scope::begin();
	resetOrderIngress();

	{
		static const bool s_mechRestoreTrace = false;
		if (s_mechRestoreTrace)
			mc2::fmt::print_err("[MECHRESTORE v1] event=saveload_phase phase=post_destroy mechFinalized={:d} appearanceListNull={:d}\n",
				mc2::fmt::as_i32(GpuMechBatcher::instance().isFinalized() ? 1 : 0),
				mc2::fmt::as_i32((appearanceTypeList == nullptr) ? 1 : 0));
	}

	// Fresh type indices must precede restored actors, whose appearance addresses can be reused.
	GameAdapters::StaticProp::beginMissionEarly();
	GpuMechBatcher::instance().onMapLoad();
	GameAdapters::Mech::beginMission();

	// The old map retired in this open frame is never drawn again; release it before restore allocates.
	mc2::gpumem::log("reload_retire_begin");
	mc2::gpumem::drainRetired("mission_reload");

	loadProgress = 1.0f;
}

// Reset the turn counters and bring up ABL, the TGL and the mission heap.
void Mission::loadResetSimState(MissionLoadFrame& f) {
	auto& tmpString = f.tmpString;
	(*std::format_to_n(tmpString,sizeof(tmpString) - 1,"{:d}",mc2::fmt::as_i32(mc2::time::ticks32())).out = '\0');

				
	turn = 0;
	mc2::render_view::resetClock();
	restoreCombatClock(*mc2::save::readSavedCombatClock(f.loadFile, f.saveV2));
	terminationCounterStarted = 0;
	terminationResult = mis_PLAYING;
	forcedTerminationResult = mis_PLAYING;

	initABL();

	initBareMinimum();
	loadProgress = 4.0f;
	initTGLForMission();
}

// Open gamesys.fit and read the weapon ranges and the general visual / sensor settings.
void Mission::loadGameSystemRanges(MissionLoadFrame& f) {
	auto& result = f.result; FitIniFile* const gameSystemFile = &f.gameSystemFile; auto& forestMoveCost = f.forestMoveCost;
	//--------------------------------------------------------------
	// Start the Mission Heap
	
	
	//--------------------------
	// Load Game System stuff...
	FullPathFileName fullGameSystemName;
	fullGameSystemName.init(missionPath, "gamesys", ".fit");
	
	result = gameSystemFile->open(fullGameSystemName);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->seekBlock("WeaponRanges");
	gosASSERT(result == NO_ERR);

	float span[2];
	result = gameSystemFile->readIdFloatArray("Short", span, 2);
	gosASSERT(result == NO_ERR);
	WeaponRanges[WEAPON_RANGE_SHORT][0] = span[0];
	WeaponRanges[WEAPON_RANGE_SHORT][1] = span[1];

	result = gameSystemFile->readIdFloatArray("Medium", span, 2);
	gosASSERT(result == NO_ERR);
	WeaponRanges[WEAPON_RANGE_MEDIUM][0] = span[0];
	WeaponRanges[WEAPON_RANGE_MEDIUM][1] = span[1];

	result = gameSystemFile->readIdFloatArray("Long", span, 2);
	gosASSERT(result == NO_ERR);
	WeaponRanges[WEAPON_RANGE_LONG][0] = span[0];
	WeaponRanges[WEAPON_RANGE_LONG][1] = span[1];

	result = gameSystemFile->readIdFloatArray("OptimalRangePoints", OptimalRangePoints, 5);
	gosASSERT(result == NO_ERR);

	OrderRanges[0] = OrderRanges[1] = OrderRanges[2] = 0.0f;	// optional, as in Mission::init
	gameSystemFile->readIdFloatArray("OrderRanges", OrderRanges, 3);

	for (long i = 0; i < 5; i++)
		for (long j = 0; j < 3; j++) {
			OptimalRangePointInRange[i][j] = false;
			if (OptimalRangePoints[i] > WeaponRanges[j][0])
				if (OptimalRangePoints[i] <= WeaponRanges[j][1])
					OptimalRangePointInRange[i][j] = true;
		}

	result = gameSystemFile->seekBlock("General");
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->readIdFloat("MaxVisualRange",maxVisualRange);
	gosASSERT(result == NO_ERR);
	MaxVisualRadius = maxVisualRange * 1.4142;

	result = gameSystemFile->readIdFloat("FireVisualRange",fireVisualRange);
	gosASSERT(result == NO_ERR);
	result = gameSystemFile->readIdULong("MaxTreeLOSBlock",MaxTreeLOSCellBlock);
	if (result != NO_ERR)
		MaxTreeLOSCellBlock = 5;

	result = gameSystemFile->readIdFloatArray("WeaponRange", WeaponRange, NUM_FIRERANGES);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->readIdFloat("DefaultAttackRange", DefaultAttackRange);
	if (result != NO_ERR)
		DefaultAttackRange = 75.0;

	result = gameSystemFile->readIdFloat("BaseSensorRange",baseSensorRange);
	gosASSERT(result == NO_ERR);

	for (int i = 0; i < 256; ++i) visualRangeTable[i] = 0;
	result = gameSystemFile->readIdLongArray("VisualRangeTable",visualRangeTable,256);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->readIdFloat("BaseHeadShotElevation",BaseHeadShotElevation);
	if (result != NO_ERR)
		BaseHeadShotElevation = 1.0f;

	result = gameSystemFile->readIdLong("ForestMoveCost", forestMoveCost);
	gosASSERT(result == NO_ERR);
	result = gameSystemFile->readIdFloat("MaxUnitExtractDistance",MaxExtractUnitDistance);
	if (result != NO_ERR)
		MaxExtractUnitDistance = 1280.0f;
}

// Read the component list, the god-mode / footprint flags and the mover game-system blocks.
void Mission::loadGameSystemGeneral(MissionLoadFrame& f) {
	auto& result = f.result; FitIniFile* const gameSystemFile = &f.gameSystemFile;
	//----------------------------------------------------------------------
	// Now that we have some base values, load the master component table...
	if (!MasterComponent::masterList) {
		FullPathFileName compFileName;
		compFileName.init(objectPath,"compbas",".csv");
#ifdef _DEBUG
		long loadErr = 
#endif
			MasterComponent::loadMasterList(compFileName, 255, baseSensorRange);
		gosASSERT(loadErr == NO_ERR);

		// EQUIPMENT-SOURCE-FLIP-SWITCH-1: gated green-stat overlay (no-op OFF).
		overlayGeneratedEquipmentStatsIfEnabled();
		// EQUIP-ADD-FILL-1 (S2): gated ADD pass -- mod defs fill UNDEFINED
		// compbas ordinals (no-op OFF). Before the registry rebuild below.
		applyEquipmentAddFillIfEnabled(baseSensorRange);
		// EQUIPMENT-REGISTRY-FACADE-1: gated parallel registry build (no-op OFF).
		buildAndDumpEquipmentRegistryIfEnabled();
		// FIRE-EXECUTOR-REGISTRY-1 (E7): gated fireExecutor lookup proof (no-op OFF).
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
	gosASSERT(result == NO_ERR);
	
	result = gameSystemFile->readIdLong("BonusPointsPerTon",resourcesPerTonDivided);
	gosASSERT(result == NO_ERR);
	
#ifndef FINAL
 	result = gameSystemFile->readIdFloat("CheatHitDamage",CheatHitDamage);
	if (result != NO_ERR)
		CheatHitDamage = 5.0f;
#endif
	
	//---------------------------------------
	// Read in difficulty here if it exits.
	InitDifficultySettings(gameSystemFile);

	result = Mover::loadGameSystem(gameSystemFile, maxVisualRange);
	gosASSERT(result == NO_ERR);

	result = BattleMech::loadGameSystem(gameSystemFile);
	gosASSERT(result == NO_ERR);

	//--------------------------------------------------------------------
	result = GroundVehicle::loadGameSystem(gameSystemFile);
	gosASSERT(result == NO_ERR);
}

// Read the mine, smoke and fire settings.
void Mission::loadGameSystemHazards(MissionLoadFrame& f) {
	auto& result = f.result; FitIniFile* const gameSystemFile = &f.gameSystemFile;
	result = gameSystemFile->seekBlock("Mine");
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->readIdFloat("BaseDamage", MineDamage);
	gosASSERT(result == NO_ERR);
		
	result = gameSystemFile->readIdFloat("SplashDamage", MineSplashDamage);
	gosASSERT(result == NO_ERR);
		
	result = gameSystemFile->readIdFloat("SplashRange", MineSplashRange);
	gosASSERT(result == NO_ERR);
		
	result = gameSystemFile->readIdLong("Explosion", MineExplosion);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->readIdLong("MineLayThrottle", MineLayThrottle);
	if (result != NO_ERR)
		MineLayThrottle = 50;

	result = gameSystemFile->readIdLong("MineSweepThrottle", MineSweepThrottle);
	if (result != NO_ERR)
		MineSweepThrottle = 50;

	result = gameSystemFile->readIdFloat("MineWaitTime", MineWaitTime);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->readIdFloat("StrikeWaitTime", StrikeWaitTime);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->readIdFloat("StrikeTimeToImpact", StrikeTimeToImpact);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->seekBlock("Smoke");
	gosASSERT(result == NO_ERR);
	
	result = gameSystemFile->readIdLong("MaxSmokeSpheres",totalSmokeSpheres);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->readIdLong("TotalSmokeShapeSize",totalSmokeShapeSize);
	gosASSERT(result == NO_ERR);

	result = gameSystemFile->seekBlock("Fire");
	gosASSERT(result == NO_ERR);
	
	result = gameSystemFile->readIdLong("MaxFiresBurning", maxFiresBurning);
	gosASSERT(result == NO_ERR);
	
	result = gameSystemFile->readIdFloat("MaxFireBurnTime", maxFireBurnTime);
	gosASSERT(result == NO_ERR);
}

// Read the mission settings, the sky and the script name from the mission .fti staged before teardown.
void Mission::loadMissionSettings(MissionLoadFrame& f) {
	auto& loadFileName = f.loadFileName; auto& result = f.result;
	auto& currentPacket = f.currentPacket; auto& missionFile = f.missionFile; auto& rps = f.rps;
	duration = 60;

	++currentPacket;   // the mission .fti (packet 2) was read and checked before teardown
	++currentPacket; // The combat clock was validated before teardown and restored before object loading.
	result = missionFile.open(reinterpret_cast<const char*>(f.missionText.data()), static_cast<int>(f.missionText.size()));
	if (result != NO_ERR)
		STOP(("Mission Data missing from IN-Mission Save 2"));

	if (missionFile.seekBlock( "MissionSettings" ) != NO_ERR)
		STOP(("MissionSettings missing from IN-Mission Save"));

	result = missionFile.readIdString( "MissionName"					, missionFileName,79);
	if (result != NO_ERR)
		STOP(("Mission Name missing from IN-Mission Save"));
	saveloadTrace("load_slotMission", loadFileName, missionFileName);
	GameAdapters::StaticProp::beginMissionLate(missionFileName);

	result = missionFile.readIdFloat( "TimeLimit"						, m_timeLimit );
	if (result != NO_ERR)
		STOP(("Time Limit  missing from IN-Mission Save"));

	result = missionFile.readIdLong( "ResourcePoints"					, rps );
	if (result != NO_ERR)
		STOP(("Resource Points missing from IN-Mission Save"));
	LogisticsData::instance->strikes.load([&](const char* key, long& n) { return missionFile.readIdLong(key, n) == NO_ERR; });

	result = missionFile.readIdUChar( "scenarioTuneNum"					, missionTuneNum );
	if (result != NO_ERR)
		STOP(("Scenario Tune Num missing from IN-Mission Save"));

	result = missionFile.readIdLong("OperationId"						, operationId);
	if (result != NO_ERR)
		STOP(("Operation ID missing from IN-Mission Save"));

	result = missionFile.readIdLong("MissionId"							, missionId);
	if (result != NO_ERR)
		STOP(("MissionId missing from IN-Mission Save"));

	result = missionFile.readIdLong("ABLScriptHandle"					, missionScriptHandle);
	if (result != NO_ERR)
		STOP(("ABL Script Handle missing from IN-Mission Save"));

	result = missionFile.readIdBoolean("Active"							, active);
	if (result != NO_ERR)
		STOP(("Active flag missing from IN-Mission Save"));

	result = missionFile.readIdFloat("ActualTime"						, actualTime);
	if (result != NO_ERR)
		STOP(("Actual Time missing from IN-Mission Save"));

	result = missionFile.readIdFloat("RunningTime"						, runningTime);
	if (result != NO_ERR)
		STOP(("Running Time missing from IN-Mission Save"));

	result = missionFile.readIdFloat("ScenarioTime"						, scenarioTime);
	if (result != NO_ERR)
		STOP(("ScenarioTime missing from IN-Mission Save"));

	result = missionFile.readIdFloat("DropZoneX"						, dropZone.x);
	if (result != NO_ERR)
		STOP(("DropZoneX missing from IN-Mission Save"));

	result = missionFile.readIdFloat("DropZoneY"						, dropZone.y);
	if (result != NO_ERR)
		STOP(("DropZoneY missing from IN-Mission Save"));

	result = missionFile.readIdFloat("DropZoneZ"						, dropZone.z);
	if (result != NO_ERR)
		STOP(("DropZoneZ missing from IN-Mission Save"));

	// The script state of a save from this build (see Mission::save); an older save has no flag and keeps what the load left.
	{
		Timer::State timerStates[SCENARIO_TIMER_8 - SCENARIO_TIMER_1 + 1];
		bool alarm = GeneralAlarm;
		if (mc2::save::readScriptState<FitIniFile, Timer::State>(missionFile, alarm, std::span<float>(globalMissionValues, MAX_GLOBAL_MISSION_VALUES), timerStates)) {
			GeneralAlarm = alarm;
			if (timerManager)
				for (int id = SCENARIO_TIMER_1; id <= SCENARIO_TIMER_8; ++id)
					timerManager->getTimer(id)->restore(timerStates[id - SCENARIO_TIMER_1]);
		}
	}

	result = missionFile.seekBlock("TheSky");
	if (result != NO_ERR)
		theSkyNumber = DEFAULT_SKY;
	else
	{
		result = missionFile.readIdLong("SkyNumber",theSkyNumber);
		if (result != NO_ERR)
			theSkyNumber = DEFAULT_SKY;
			
		if ((theSkyNumber < 1) || (theSkyNumber > 21))
			theSkyNumber = DEFAULT_SKY;
	}
	gos_PrefetchSkyNumber(static_cast<int>(theSkyNumber));

	const auto mod = PlayerFrontEnd::activeModId();
	if (mod == "mw4_campaign" || mod == "mw4_battles")
		fieldGuide.load(missionFile);
	result = missionFile.seekBlock( "Script" );
	if (result != NO_ERR)
		STOP(("Mission ABL Script missing from In-Mission Save"));
	else
	{
		result = missionFile.readIdString( "ScenarioScript"					, missionScriptName,79 );
		if (result != NO_ERR)
			missionScriptName[0] = 0;
	}
}
// In-mission save restore. Each phase is a member helper declared in mission.h, run in the original order, so the
// packets are read from the save file in the order Mission::save wrote them; the shared locals live in
// MissionLoadFrame.
// The undo file a failed way back left behind; the next load removes it (a file of another process is never touched).
static std::string s_retainedUndo;

void Mission::load (mc2::czstring loadFileName)
{
	if (mc2::net::active()) return;
	if (!s_retainedUndo.empty()) {
		std::error_code ec;
		std::filesystem::remove(s_retainedUndo, ec);
		s_retainedUndo.clear();
	}
	const graphics::HangLoadScope openLoad;	// a quick load holds the frame counter still on purpose
	// A quick load opens the same load-pump scope a mission load has: without it loading_work() runs inline and the window thread
	// pumps nothing through the terrain material load, so the gap crosses the SLOW_LOAD limit (splat-load-stall-1).
	struct LoadPump {
		bool owned = graphics::loading_phase().empty();
		LoadPump() { if (owned) { graphics::begin_loading_events(); graphics::loading_events_phase("quick_load"); } }
		~LoadPump() { if (owned) graphics::end_loading_events(); }
	} loadPump;
	struct SimulationPhase {
		bool previous = simPresentationPass;
		SimulationPhase() { simPresentationPass = false; }
		~SimulationPhase() { simPresentationPass = previous; }
	} simulationPhase;
	MissionLoadFrame f;
	s_stagingIoFailed = false;   // the flag belongs to this load: an earlier refusal must not word a later one
	f.loadFileName = loadFileName;
	loadPrologue(f);

	// The mission as it stands, written before anything of it is touched: a load refused after the teardown goes back to this file.
	struct UndoFile {
		MissionLoadFrame frame;
		std::string path;
		bool keep = false;   // a file a failed way back could not use stays, so the mission in it is not lost with it
		void release() {
			frame.loadFile.close();
			removeSaveScratchFile(frame.scriptScratch);
			if (path.empty())
				return;
			if (keep) {
				s_retainedUndo = path;
				MC2_LOG(Io, Warn, "load: the mission before the load stays saved in {}", path);
			} else {
				std::error_code ec;
				std::filesystem::remove(path, ec);
			}
			path.clear();
		}
		~UndoFile() { release(); }
	} undo;
	bool undoReady = false;
	bool undoRefused = false;
	const auto originalRules = mc2::rules::current();

	auto showIncompatibleSave = [&] {
		if (f.openFailed || f.incompatibleSave || undoRefused) {
			char message[256]{};
			if (f.openFailed)
				mc2::fmt::to_buf(message, "The quicksave could not be read.");
			else if (undoRefused)
				mc2::fmt::to_buf(message, "Quick Load could not first keep your mission safe. Nothing was loaded; the current mission goes on.");
			else if (s_stagingIoFailed)
				mc2::fmt::to_buf(message, "Quick Load could not write its temporary file. The save is fine; the current mission goes on.");
			else if (f.campaignRefused && !missingPackName().empty())
				mc2::fmt::to_buf(message, "{}", missingPackSentence(false));
			else if (f.campaignRefused)
				mc2::fmt::to_buf(message, "This saved game could not be loaded: its campaign file is missing or damaged.");
			else if (f.otherMissionRefused)
				mc2::fmt::to_buf(message, "Quick Load refused: different mission or mod. Use Load Game to change missions.");
			else
				cLoadString(IDS_QUICKSAVE_VERSION_WRONG, message, sizeof(message) - 1);
			MC2_LOG(Io, Warn, "save rejected: {}", message);
			if (missionInterface)
				missionInterface->getControlGui()->setChatText("", message, 0, 0xffffffff);
		}
	};
	extern bool g_resaveAfterQuickload;
	if (openSaveFile(f)) {
		g_resaveAfterQuickload = false;
		loadRestoreInput(f);
		showIncompatibleSave();
		return;
	}

	// The undo file: the running mission in the temp folder (the save folder when that fails), under a name only this load owns.
	auto writeUndo = [&]() -> bool {
		std::random_device entropy;
		char name[160];
		(*std::format_to_n(name, sizeof(name) - 1, "mc2undo-{:d}-{:d}-{:08x}{:08x}.undo.ims", mc2::fmt::as_i32(mc2::platform::ProcessId()),
			mc2::fmt::as_i32(mc2::time::ticks32()), static_cast<unsigned>(entropy()), static_cast<unsigned>(entropy())).out = '\0');
		std::error_code ec;
		std::string folders[2] = {std::filesystem::temp_directory_path(ec).string(), savePath};
		if (ec)
			folders[0].clear();
		for (auto& folder : folders) {
			if (folder.empty())
				continue;
			if (folder.back() != '/' && folder.back() != '\\')
				folder += static_cast<char>(std::filesystem::path::preferred_separator);
			undo.path = folder + name;
			if (saveWritten(undo.path.c_str(), false) == SaveResult::written)
				return true;
			std::filesystem::remove(undo.path, ec);
			undo.path.clear();
		}
		return false;
	};

	// The environment recompiles its saved source names before loadLogistics publishes all rules.
	// Select the saved library now, after validation, while the simulation is stopped.
	// Every packet read after teardown is staged first: a short read or a scratch write on a full disk refuses the load and the
	// running mission stays. So is the way back: the undo file is written, opened and staged like the save before the teardown.
	const bool tornDown = mc2::stageBeforeTeardown(
		[&] {
			if (!stageLoadPackets(f))
				return false;
			const bool stagingIo = s_stagingIoFailed;
			undoReady = writeUndo();
			if (undoReady) {
				undo.frame.loadFileName = undo.path.c_str();
				undoReady = !openSaveFile(undo.frame) && stageLoadPackets(undo.frame);
			}
			s_stagingIoFailed = stagingIo;
			if (!undoReady) {
				MC2_LOG(Io, Warn, "load: the running mission could not be kept safe first; the load is refused and the mission stays");
				undoRefused = true;
				undo.release();
			}
			return undoReady;
		},
		[&] {
			auto savedRules = originalRules;
			savedRules.ai = f.savedAi;
			mc2::rules::publish(savedRules);
			loadDestroyAndRestore();
		},
		[&] {
			removeSaveScratchFile(f.scriptScratch);
			f.incompatibleSave = true;
			g_resaveAfterQuickload = false;
			loadRestoreInput(f);
			showIncompatibleSave();
		});
	if (!tornDown)
		return;
	// The phases after the teardown; false when the save was refused part way, leaving a half-built mission.
	auto buildMission = [&](MissionLoadFrame& frame) {
		struct ScriptScratch {
			const FullPathFileName& name;
			~ScriptScratch() { removeSaveScratchFile(name); }   // whichever way the load ends
		} scriptScratch{frame.scriptScratch};
		loadResetSimState(frame);
		loadGameSystemRanges(frame);
		loadGameSystemGeneral(frame);
		loadGameSystemHazards(frame);
		loadMissionSettings(frame);
		loadAblAndManagers(frame);
		loadTerrain(frame);
		loadMovement(frame);
		loadMissionScript(frame);
		if (frame.incompatibleSave)
			return false;
		loadWarriorsAndPartsHeader(frame);
		loadParts(frame);
		loadTeamsAndObjects(frame);
		loadObjectivesCommanders(frame);
		loadWeatherCamera(frame);
		loadInterface(frame);
		loadLogistics(frame);
		if (frame.incompatibleSave)
			return false;
		loadActivateAndFinalize();
		return true;
	};
	bool completed = buildMission(f);
	bool recovered = false;
	if (!completed && afterTeardownRefusal(undoReady, f.loadingUndo) == AfterRefusal::reloadUndo) {
		// The half-built mission goes down exactly as the splash path would take it down; the mission before the load comes up in
		// its place with the campaign and the rules it had.
		MC2_LOG(Io, Warn, "load: the save was refused after the mission was taken down; going back to the mission before the load");
		auto savedRules = originalRules;
		savedRules.ai = undo.frame.savedAi;
		mc2::rules::publish(savedRules);
		loadDestroyAndRestore();
		undo.frame.loadingUndo = true;
		recovered = buildMission(undo.frame);
		if (recovered)
			MC2_LOG(Io, Info, "load: back at the mission before the load");
		else
			MC2_LOG(Io, Error, "load: going back to the mission before the load failed; the splash screen follows");
	}
	if (!completed)
		g_resaveAfterQuickload = false;   // a load that went through keeps the re-save a test run asked for
	loadRestoreInput(f);
	if (completed || recovered) {
		if (recovered) {
			const char* sentence = "Quick Load failed: the save is damaged or does not fit this version. Your mission continues from the moment before the load.";
			MC2_LOG(Io, Warn, "save rejected: {}", sentence);
			if (missionInterface)
				missionInterface->getControlGui()->setChatText("", sentence, 0, 0xffffffff);
		}
		autosave::resetMission(this, scenarioTime);
		return;
	}
	undo.keep = undoReady;   // the way back failed too: the file it used is not thrown away
	showIncompatibleSave();
	endMission(MissionEnd::LoadRefused);
	logistics->start(log_SPLASH);
	logistics->getMissionBegin()->beginSplash();
}
