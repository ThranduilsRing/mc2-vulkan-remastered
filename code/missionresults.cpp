#define MISSIONRESULTS_CPP
/*************************************************************************************************\
MissionResults.cpp			: Implementation of the MissionResults component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"missionresults.h"
#include <algorithm>
#include <vector>
#include "campaign_shell.h"
#include "logistics_ui_guards.h"
#include"mclib.h"
#include"objmgr.h"
#include"mech.h"
#include"logisticsvariant.h"
#include"mechicon.h"
#include"logisticsdata.h"
#include"salvagemecharea.h"
#include"gvehicl.h"
#include"economy_rules.h"
#include"mod_limits.h"
#include"../mclib/campaign_mod_catalogue.h"
#include"team.h"
#include"pilotreviewarea.h"
#include"screen_settle_capture.h"
#include"gamesound.h"
#include "../res/strings.res.h"
#include"../GuiRuntime/PlayerFrontEnd.h"
#include"../GuiRuntime/GuiRuntime.h"   // GetDisplaySize (MECH-ICON-BLANK-1 gui bridge)
#include"../GameOS/gameos/gos_dev_shell.h"   // RESULTS-CAPTURE-1
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include "Gates/gate.h"
#include "mc2fmt.h"
#include "mission_shot.h"
#include "save_staged.h"
#include "menu_save.h"
#include "objective_text.h"
#include "Platform/FileSystem.hpp"
#include "Platform/NativeFile.hpp"
#include "Gates/own/MC2_SOAK_SCRIPTED_RESULTS.h"

void mc2MissionStartShot(std::string_view missionName)
{
	gos_dev_shell::scheduleScreenshot((std::string("mission_start_") + std::string(missionName)).c_str());
}

bool MissionResults::FirstTimeResults = true;
MissionResults::MissionResults()
{
	pSalvageScreen = nullptr;
	pPilotScreen = nullptr;
	bDone = 0;
	bPilotStarted = 0;
}

MissionResults::~MissionResults()
{
	if (pSalvageScreen)
		pSalvageScreen.reset();
	pSalvageScreen = nullptr;

	if (pPilotScreen)
		pPilotScreen.reset();
	pPilotScreen = nullptr;
}

bool MissionResults::beginOwnPage( bool lost )
{
	pShellScreen = mc2::shell::open( "result", lost );
	if ( !mc2::shell::settles( pShellScreen.get() ) )
	{
		// A campaign whose result page does not settle (MW4) shows it with our pages after it, as after any other win; the end follows.
		const bool hasPage = pShellScreen != nullptr;
		pShellScreen.reset();
		if ( !lost && hasPage )
		{
			begin();
			afterWin = false;   // closeCampaign() never runs end(), which clears it
			finalWin = true;    // but closing on the pages still saves the campaign's final result
			return true;
		}
		return false;
	}
	shellFrames = 0;
	lostPage = lost;
	pageBehind.reset();
	pShellScreen->begin();
	bDone = false;
	finalWin = !lost;   // a won last mission's own result page
	return true;
}

void MissionResults::begin()
{
	afterWin = true;	// begin runs only after a win (Logistics::update, log_MISSION)
	finalWin = false;
	lostPage = false;
	pageBehind.reset();

	if ( soundSystem )
		soundSystem->stopSupportSample();


	if ( !MPlayer )
	{
		pShellScreen = mc2::shell::open( "result" );
		shellFrames = 0;
		if ( pShellScreen )
		{
			pShellScreen->begin();
			bDone = false;   // still set by the mission before when this campaign has no screen of ours here
			if ( mc2::shell::settles( pShellScreen.get() ) ) return;
		}
		char path[256];
		FitIniFile file;

		// One decision for the screen and the pilot-review sequencing: the campaign flag, or a vehicle row the screen would list.
		const bool salvageScreen = mc2::rules::showSalvageScreen( !LogisticsData::instance->skipSalvageScreen(), SalvageMechScreen::vehicleRowCount() );

		if ( salvageScreen )
		{
			pSalvageScreen = std::make_unique<SalvageMechScreen>();
			strcpy( path, artPath );
			strcat( path, "mcui_mr_layout.fit" );
			
			if ( NO_ERR != file.open( path ) )
			{
				char error[256];
				mc2::fmt::to_buf(error, "couldn't open file {}", mc2::fmt::safe(path));
				Assert( 0, 0, error );
				pSalvageScreen.reset();	// absent screen is the update()/render() contract; an un-init'd one is not
				bDone = true;
				return;
			}
			pSalvageScreen->init( &file );
			file.close();	
			bDone = false;
		}
			
		if ( !LogisticsData::instance->skipPilotReview() )
		{
		
			strcpy( path, artPath );
			strcat( path, "mcui_mr_layout.fit" );

			pPilotScreen = std::make_unique<PilotReviewScreen>();
			if ( NO_ERR != file.open( path ) )
			{
				char error[256];
				mc2::fmt::to_buf(error, "couldn't open file {}", mc2::fmt::safe(path));
				Assert( 0, 0, error );
				pPilotScreen.reset();
				bDone = true;
				return;
			}
			pPilotScreen->init( &file );
			bDone = 0;
			if ( salvageScreen )
				bPilotStarted = 0;
			else
				bPilotStarted = 1;
		}
	}
	else
	{
		if ( !mpStats.staticCount )
		{
			mpStats.init();

		}

		if ( mpStats.getStatus() != LogisticsScreen::RUNNING )
			mpStats.begin();

		bDone = false;
	}
}

void MissionResults::init()
{

}

void MissionResults::end()
{
	//Need to save the game here so salvage and pilot promotion get saved as well!
	// Pity we never call ::end!
	pageBehind.reset();
	finalWin = false;
	const bool won = std::exchange( afterWin, false );	// cleared by every end: a later loss, load or New Campaign starts without it
	// A career saves to its own file only: the name below is made from the mission, so it would replace a normal campaign's save of the same map.
	if ( LogisticsData::instance->career.active() )
	{
		if ( !MPlayer )
			LogisticsData::instance->saveHubTransaction();
		return;
	}
	const std::string pMissionName = LogisticsData::instance->getLastMission();

	if ( !pMissionName.empty() && !LogisticsData::instance->isSingleMission() && !LogisticsData::instance->campaignOver() && !MPlayer )
	{
		char name[256];
		cLoadString( IDS_AUTOSAVE_NAME, name, 255 );
		char fullName[256];
		mc2::limits::formatSaveName( fullName, name, pMissionName.c_str() );
		const auto notice = mc2::saveMissionResult( fullName, won );
		if ( !notice.empty() ) mc2::pendingSaveNotice = notice;
	}
}

bool MissionResults::quitBlocked() const
{
	// The pick is set when the player confirms it (pilotreviewarea.cpp), and the page's exit actions run on its own button: no quit does either.
	if ( pShellScreen )
		return true;
	if ( !pPilotScreen || pPilotScreen->listFinished() )
		return false;
	// The new rank is booked when the pilot screen is built, the pick only when its panel is confirmed, and a panel opens when the scroll
	// reaches its pilot: until the list has run out, any promoted pilot may still owe one.
	long count = LogisticsData::instance->getPilotCount();
	std::vector<LogisticsPilot*> pilots( std::max( 0L, count ) );
	LogisticsData::instance->getPilots( pilots.data(), count );
	return std::ranges::any_of( pilots, []( LogisticsPilot* pilot ) { return !pilot->isDead() && pilot->isUsed() && pilot->promotePilot(); } );
}

bool MissionResults::quitNeedsAsk() const
{
	return mc2::logistics_ui::quitSaveChoice( MPlayer != nullptr, afterWin, finalWin, LogisticsData::instance->career.active() ) != mc2::logistics_ui::QuitSave::None;
}

void MissionResults::closeOnQuit()
{
	if ( !quitNeedsAsk() )
		return;
	if ( pSalvageScreen )
	{
		pSalvageScreen->updateSalvage();
		pSalvageScreen.reset();
	}
	if ( pPilotScreen )
	{
		pPilotScreen->updatePilots();
		pPilotScreen.reset();
	}
	saveOnQuit();
}

void MissionResults::retryQuitSave()
{
	afterWin = quitAfterWin;
	finalWin = quitFinalWin;
	saveOnQuit();
}

void MissionResults::saveOnQuit()
{
	const auto choice = mc2::logistics_ui::quitSaveChoice( MPlayer != nullptr, afterWin, finalWin, LogisticsData::instance->career.active() );
	if ( choice == mc2::logistics_ui::QuitSave::None )
		return;
	quitAfterWin = afterWin;
	quitFinalWin = finalWin;
	end();
	// A career saves through its hub transaction, which reports a failure only by this flag.
	if ( LogisticsData::instance->career.active() && LogisticsData::instance->hubSaveFailed )
		mc2::pendingSaveNotice = mc2::kSaveFailedText;
	if ( choice == mc2::logistics_ui::QuitSave::FinalSave )
	{
		char name[256];
		cLoadString( IDS_FINAL_MISSION, name, 255 );
		const auto notice = mc2::saveMissionResult( name, true );
		if ( !notice.empty() ) mc2::pendingSaveNotice = notice;
	}
}

std::string mc2::saveMissionResult( std::string base, bool won )
{
	platform::CreateSaveDirectory( savePath );
	const auto pathOf = []( const std::string& saved ) { return std::string( savePath ) + saved + ".fit"; };
	const auto readOwner = [&]( const std::string& saved ) {
		AutosaveOwner owner;
		const auto path = pathOf( saved );
		const auto exists = saveExists( path );
		if ( !exists ) { owner.error = true; return owner; }
		owner.present = *exists;
		FitIniFile old;
		long mark = 0;
		if ( owner.present && old.open( path.c_str(), READ, 50, true ) == NO_ERR && old.seekBlock( "General" ) == NO_ERR &&
			old.readIdLong( "AfterMissionSave", mark ) == NO_ERR && mark == 1 )
		{
			owner.marked = true;
			owner.campaign = objective_text::readPlain( old, "CampaignFile" ).value_or( "" );
			owner.mod = objective_text::readPlain( old, "ActiveMod" ).value_or( "" );
			owner.playthrough = objective_text::readPlain( old, "Playthrough" ).value_or( "" );
		}
		return owner;
	};
	CharLower( base.data() );
	const auto choose = [&] {
		return autosaveName( base, won, LogisticsData::instance->getCampaignName(),
			PlayerFrontEnd::saveModField( PlayerFrontEnd::activeModId() ), readOwner, playthroughForAutosave() );
	};
	const auto target = choose();
	if ( target.name.empty() ) return kSaveFailedText;
	FitIniFile file;
	std::string notice;
	saveAfterMission( pathOf( target.name ), file,
		[]( FitIniFile& f ) { return LogisticsData::instance->save( f, true ); },
		[&]( const auto& from, const auto& to ) {
			if ( target.overwrite ) {
				const auto now = choose();
				if ( !now.overwrite || now.name != target.name ) return false;
			}
			return platform::ReplaceNativeFile( from, std::filesystem::u8path( to ), target.overwrite );
		},
		[]( const auto& scratch ) { platform::RemovePath( scratch.c_str() ); }, notice );
	return notice;
}

void MissionResults::update()
{
	userInput->setMouseCursor( mState_NORMAL );
	userInput->mouseOn();

	// CRASH-SOAK harness (MC2_SOAK_AUTOWIN): the post-win results flow
	// (salvage mech screen, then pilot promotion/review screen) needs a
	// "Done" click to dismiss each panel. Under the soak gate, synthesize
	// that click programmatically so the campaign walks itself unattended.
	// We mirror exactly what each screen's Done button does:
	//   - SalvageMechScreen::handleMessage  -> who == 101
	//   - PilotReviewScreen::handleMessage  -> who == aMSG_DONE (110), but
	//     it self-gates on entryAnim.isDone(), so a repeated nudge is safe.
	// A short settle dwell per panel lets entry anims finish (matches the
	// human-pace dismissal) before we fire. Single-player only; default OFF
	// (env unset) is byte-identical. Cached at first call.
	static const bool s_soakAutoWin = mc2::gate::get<"MC2_SOAK_AUTOWIN">();
	// MC2_SOAK_SCRIPTED_RESULTS: a scripted player (MC2_INPUT_SCRIPT) clicks the salvage rows and Done itself; the soak leaves those screens to it.
	static const bool scriptedPlayer = mc2::gate::get<"MC2_SOAK_SCRIPTED_RESULTS">();
	if ( s_soakAutoWin && !MPlayer )
	{
		static float s_soakResultsDwell = 0.0f;
		s_soakResultsDwell += frameLength;
		if ( s_soakResultsDwell >= 0.75f )
		{
			s_soakResultsDwell = 0.0f;
			if ( pSalvageScreen && !pSalvageScreen->donePressed() && !scriptedPlayer )
			{
				mc2::fmt::print_out("[SOAK] results dismiss screen=salvage\n");
				fflush(stdout);
				pSalvageScreen->handleMessage( 101, 101 );
			}
			else if ( pPilotScreen && !( scriptedPlayer && pSalvageScreen && !pSalvageScreen->donePressed() ) && ( !mc2::screen_settle::promotionCaptureActive() || pPilotScreen->listFinished() ) )   // promotion capture: wait for the scroll (and any promotion panel) to run out
			{
				mc2::fmt::print_out("[SOAK] results dismiss screen=pilot\n");
				fflush(stdout);
				bPilotStarted = true; // salvage normally sets this on its Done
				pPilotScreen->handleMessage( aMSG_DONE, aMSG_DONE );
			}
		}
	}

	if ( pShellScreen )
	{
		pShellScreen->update();
		if ( pShellScreen->getStatus() == LogisticsScreen::RUNNING && !( s_soakAutoWin && !scriptedPlayer && ++shellFrames > 60 ) ) return;
		if ( lostPage ) pageBehind = std::move( pShellScreen ); else pShellScreen.reset();
		return;   // the click that closed the page is not one for the next screen
	}

	if ( MPlayer )
	{
		mpStats.update();
		if ( mpStats.getStatus() != LogisticsScreen::RUNNING )
			bDone = true;
	}

	else if ( !pSalvageScreen && !pPilotScreen )
		bDone = true;

	if ( pSalvageScreen )
	{
		pSalvageScreen->update();
		if ( pSalvageScreen->donePressed() )
		{
			bPilotStarted = true;		
		}

		if ( pSalvageScreen->isDone() )
		{
			pSalvageScreen->updateSalvage();
			pSalvageScreen.reset();
			pSalvageScreen = nullptr;

			if ( !pPilotScreen )
			{
				bDone = true;
			}
		}

	}
	if ( pPilotScreen && bPilotStarted)
	{
		pPilotScreen->update();
		if ( pPilotScreen->isDone() )
		{
			pPilotScreen->updatePilots();
			pPilotScreen.reset();
			pPilotScreen = nullptr;
			// take this out!
		 
			bDone = true;



			//Also should stop the support sample here. 
			soundSystem->stopSupportSample();
		}
	}

//	if (!soundSystem->isDigitalMusicPlaying())
	{
		//We're done with the win or lose tune.
		// Start the mission results tune as a loop.
		soundSystem->playDigitalMusic(RESULTS_LOOP);
	}
}

void MissionResults::render()
{
	// NOTE (MECH-ICON-BLANK-1): do NOT blanket-wrap this stack in the gui
	// bridge — tried 2026-07-04 and it mixed scale spaces (bridged widgets vs
	// non-aObject legacy draws), compressing the salvage/promotion layout.
	// The after-action screens need a per-widget bridge pass with harness
	// captures, as their own slice.

	if ( MPlayer )
	{
		mpStats.render(0, 0);
	}

	else if ( !pShellScreen && pageBehind )
		pageBehind->render();

	else if ( pShellScreen )
	{
		pShellScreen->render();
		static int s_shellShots = 0;   // RESULTS-CAPTURE-1, as below
		if ( shellFrames == 30 && mc2::gate::get<"MC2_SHOT_RESULTS">() )
			gos_dev_shell::scheduleScreenshot( ("results_shell_" + std::to_string( ++s_shellShots )).c_str() );
	}

	else if ( pSalvageScreen )
	{
		// RESULTS-CAPTURE-1 (MC2_SHOT_RESULTS + MC2_DEV_SHELL=1): deterministic
		// AAR captures — schedule an end-of-frame screenshot after the screen
		// has settled (30 frames), once per screen per process. Replaces
		// blind-timed harness screenshots.
		{
			static const bool s_shotResults = mc2::gate::get<"MC2_SHOT_RESULTS">();
			static int s_salvageFrames = 0;
			static const void* s_salvageSeen = nullptr;   // per screen instance, so a campaign walk shoots every mission
			static int s_salvageShots = 0;
			if ( s_salvageSeen != pSalvageScreen.get() ) { s_salvageSeen = pSalvageScreen.get(); s_salvageFrames = 0; }
			if ( s_shotResults && s_salvageFrames == 20 && ( s_salvageShots % 2 ) == 1 ) pSalvageScreen->scrollListToEnd();   // every second capture shows the bottom of the list
			if ( s_shotResults && s_salvageFrames >= 0 && ++s_salvageFrames == 30 )
			{
				gos_dev_shell::scheduleScreenshot( ("results_salvage_" + std::to_string( ++s_salvageShots )).c_str() );
				s_salvageFrames = -1;
			}
		}
		pSalvageScreen->render();

		//Tutorial -- ONLY do first time we get into the salvage screen.
		if (FirstTimeResults)
		{
			soundSystem->playSupportSample(-1, "tut_4a");
			FirstTimeResults = false;
		}
	}

	if ( pPilotScreen && bPilotStarted )
	{
		// RESULTS-CAPTURE-1: same one-shot for the pilot-promotion screen.
		{
			static const bool s_shotResults = mc2::gate::get<"MC2_SHOT_RESULTS">();
			static int s_promoteFrames = 0;
			static const void* s_promoteSeen = nullptr;
			static int s_promoteShots = 0;
			if ( s_promoteSeen != pPilotScreen.get() ) { s_promoteSeen = pPilotScreen.get(); s_promoteFrames = 0; }
			if ( s_shotResults && s_promoteFrames >= 0 && ++s_promoteFrames == 30 )
			{
				gos_dev_shell::scheduleScreenshot( ("results_promote_" + std::to_string( ++s_promoteShots )).c_str() );
				s_promoteFrames = -1;
			}
		}
		pPilotScreen->render();
	}
}

void MissionResults::setHostLeftDlg( const char* pName )
{
	if ( MPlayer && mpStats.getStatus() == LogisticsScreen::RUNNING )
	{
		mpStats.setHostLeftDlg( pName );
	}
}

