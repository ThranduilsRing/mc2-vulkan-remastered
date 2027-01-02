#include "game_rules.h"
#include "utils/mc2log.h"
//******************************************************************************************
// logistics.cpp - This file contains the logistics class header
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//----------------------------------------------------------------------------------

#include "logistics_internal.h"
#include "mission_end.h"
#include "campaign_shell.h"
#include "logisticsmissioninfo.h"
#include "mc2fmt.h"
#include "gos_smoke.h"
#include "Gates/gate_cold.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include <string>
#include "save_staged.h"
#include "menu_save.h"
#include "logisticsdialog.h"
#include "logistics_ui_guards.h"
#include "optionsscreenwrapper.h"
#include <string_view>
#include "Gates/preferences_values.h"
#include "career_preview.h"
#include "net/runtime.h"
#include "mploadmap.h"
#include <optional>
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "gos_render.h"   // gos_NoUserPresentRequested: the question after a lost mission needs a person at the PC
#include "Gates/own/MC2_SOAK_SCRIPTED_RESULTS.h"

void DEBUGWINS_print (mc2::czstring s, long window = 0);

// The campaign's ledger at the start of a lobby match; put back by returnToMenuFromMatch.
static std::optional<mc2::net::CampaignLedger> matchCampaign;
static bool saveNoticeOpen = false;	// the failed-save dialog (mc2::pendingSaveNotice) stands over the current screen until OK

// A window close (also Alt+F4 and Exit) on the result pages of a win does not end the game at once: BACK / EXIT asks first, and EXIT
// settles salvage, pilots and the save as Continue does, once. A failed save asks again: RETRY / EXIT WITHOUT SAVING.
enum class CloseAsk { None, Unfinished, SaveFailed };
static CloseAsk closeAsk = CloseAsk::None;
static bool closeRequested = false;
static bool closeBlocked = false;	// the question holds only BACK: a specialty pick or the campaign's result page is open
static bool resultPagesAskable = false;	// the state Logistics::update left behind: the pages hold a win and no video or notice stands over them
template <class F> struct AtExit { F f; ~AtExit() { f(); } };
template <class F> AtExit( F ) -> AtExit<F>;

extern std::unique_ptr<OptionsScreenWrapper> optionsScreenWrapper;   // mechcmd2.cpp
// The question uses the one shared LogisticsOKDialog, which the Options screen uses too: a close first closes Options, then asks.
static bool optionsOpen() { return optionsScreenWrapper && !optionsScreenWrapper->isDone(); }

// Called by the window-close path in gameosmain.cpp: true = the request is kept and the pages ask the player.
bool mc2_deferWindowClose( std::string_view )
{
	// Never without a person at the PC (a scripted run answers nothing), as the question after a lost mission.
	if ( ( gos_NoUserPresentRequested() && !mc2::gate::get<"MC2_SOAK_SCRIPTED_RESULTS">() ) || !resultPagesAskable || !LogisticsOKDialog::instance() )
		return false;
	if ( closeAsk == CloseAsk::None )
		closeRequested = true;
	return true;
}

// The Options screen stays shut meanwhile: it shares the dialog, and after a failed save the pages behind are settled and gone. The frame loop
// closes an open one and lets held steps (the dev key StopSteps) run again, so that the question can come up and be answered.
bool mc2_closeQuestionUp() { return closeAsk != CloseAsk::None || closeRequested; }

// GAMEPLAY-18.6: a career contract is settled only in the main menu's career window (CareerPreview) or by the MC2_BOOT_CAREER hook.
// With neither, the debrief and the return to the menu are skipped: the contract stays as saved and the campaign flow is the stock one,
// so a contract is never left at debrief with no settle in reach.
static bool careerSettleReachable()
{
	return mc2::career::settleReachable();   // the hub's own predicate: an active career is debriefed even with CareerPreview off
}

//----------------------------------------------------------------------------------
//class Logistics
Logistics *logistics = nullptr;

Logistics::Logistics (void)
{
	init();
}

Logistics::~Logistics (void)
{
	destroy();
}

void Logistics::init (void)
{
	active = FALSE;
	missionResults = nullptr;
	missionBegin = nullptr;
	logisticsState = log_SPLASH;
	bMovie = nullptr;
}


		
//----------------------------------------------------------------------------------
void Logistics::destroy (void)
{
	missionBegin.reset();
	missionBegin = nullptr;

	missionResults.reset();
	missionResults = nullptr;
}	
		
//----------------------------------------------------------------------------------
void Logistics::dropScreensForModLayers (void)
{
	missionResults.reset();	// built again by the next mission's results
	if (missionBegin)
		missionBegin->dropScreens();
}

void Logistics::buildScreensForModLayers (void)
{
	if (missionBegin)
		missionBegin->restoreScreens();
}

//----------------------------------------------------------------------------------
// The result box's numbers (brief 1134): the units the match started with (Mission::start took them, by the commander that owns each),
// read once at the agreed last step. One destroyed or disabled by now is lost; one the mission removed alive is neither unit nor loss;
// its pilot's kill list is its kills.
static mc2::net::MatchStats collectMatchStats (std::uint64_t ticks)
{
	std::vector<mc2::net::UnitRow> rows;
	for ( const auto& unit : mc2::net::startUnits() )
	{
		mc2::net::UnitRow row;
		row.side = unit.side;
		auto* object = unit.removed ? nullptr : ObjectManager->getByWatchID( unit.watchId );
		auto* mover = object && object->isMover() ? static_cast<MoverPtr>( object ) : nullptr;
		if ( unit.removed )
			row.down = unit.removedDown, row.kills = unit.removedKills, row.left = !unit.removedDown;
		else
			row.down = !mover || mover->isDestroyed() || mover->isDisabled(), row.kills = mover && mover->getPilot() ? mover->getPilot()->numKilled : 0;
		rows.push_back( row );
	}
	return mc2::net::tallyMatch( rows, ticks );
}

// The title MPLoadMap::getMapNameFromFile gives for this mission file (the file name where the mission has none).
static std::string matchMissionTitle (mc2::czstring fileName)
{
	char title[256] = {};
	MPLoadMap::getMapNameFromFile( fileName, std::span( title ).first( 255 ) );
	return title[0] ? std::string( title ) : std::string( fileName );
}

void Logistics::keepCampaignForMatch (void)
{
	matchCampaign.reset();
	if ( LogisticsData::instance && LogisticsData::instance->hasCampaignRules() )
		matchCampaign = mc2::net::CampaignLedger::capture( *LogisticsData::instance );
}

void Logistics::returnToMenuFromMatch (void)
{
	auto& page = mc2::net::resultPage;
	page.visible = page.continued = false;
	page.menuPending = true;	// the menu row of the proof (code/mainmenu.cpp)
	if ( matchCampaign && LogisticsData::instance && LogisticsData::instance->hasCampaignRules() )
		matchCampaign->restore( *LogisticsData::instance );
	matchCampaign.reset();
	active = true;
	if ( !missionBegin )
	{
		missionBegin = std::make_unique<MissionBegin>();
		missionBegin->init();
	}
	missionBegin->beginSplash();
	setLogisticsState( log_SPLASH );
	userInput->mouseOn();
	justStartMission = false;
	// 1785: after an agreed end both players are back in the waiting room, on the same link; without one the menu stays as it is.
	mc2::net::enterRoom();
}

//----------------------------------------------------------------------------------
void Logistics::releaseAblModules (void)
{
	// 1665: the shutdown calls this before Mission::destroy tears the mission down, so a closing on the result pages still finishes that mission.
	if ( missionResults )
		missionResults->closeOnQuit();
	if (missionBegin)
		missionBegin->releaseLogisticsBrain();
}

//----------------------------------------------------------------------------------
bool Logistics::initObjectiveFixture(mc2::czstring missionName)
{
	if (!SmokeMode::state().enabled ||
	    mc2::gate::str<"MC2_ACTIVE_MOD">() != "objectives_e6e" ||
	    (std::string_view(missionName) != "e6e_win" && std::string_view(missionName) != "e6e_loss") ||
	    mc2::gate::get<"MC2_SOAK_AUTOWIN">() ||
	    mc2::gate::isNonEmpty<"MC2_BOOT_TO_BAY">() ||
	    mc2::rules::campaignToggle("@purchase-all", mc2::gate::get<"MC2_PURCHASE_ALL">())) {
		mc2::fmt::print_err("[OBJECTIVE_FIXTURE] incompatible boot configuration\n");
		return false;
	}

	logisticsData.init();
	if (!logisticsData.setCurrentMission(missionName)) {
		mc2::fmt::print_err("[OBJECTIVE_FIXTURE] mission missing from fixture campaign\n");
		return false;
	}
	objectiveFixture = true;
	return true;
}

void Logistics::start (long startMode)
{
	ZoneScopedN("Logistics::start");
	if (startMode == log_RESULTS && objectiveFixture) {
		// Settlement must retain the tactical objectives and their observation until availability is applied.
		if (scenarioResult == mis_PLAYER_WIN_BIG) {
			logisticsData.setMissionCompleted();
			logisticsData.updateAvailability();
		}
		quitGame = true;
		return;
	}
	bMissionLoaded  = 0;
	userInput->setMouseCursor( mState_LOGISTICS );
	// Record the inherited cursor state to diagnose missing cursors after loading.
	if ( false )
	{
		bool f = mc2::log::enabled(mc2::log::Cat::Ui, mc2::log::Level::Info);
		if (f) { MC2_LOG(Ui, Info, "[CURSOR] Logistics::start startMode={:d} drawMouse={:d}", mc2::fmt::as_i32(startMode), mc2::fmt::as_i32(static_cast<int>(UserInput::drawMouse)));   }
	}

	// Campaigns without intro videos still need a cursor after the load screen hides it.
	userInput->mouseOn();

	DWORD localRenderer = prefs.renderer;
	if (prefs.renderer != 0 && prefs.renderer != 3)
		localRenderer = 0;

   	bool localFullScreen = prefs.fullScreen;
   	bool localWindow = !prefs.fullScreen;
   	if (Environment.fullScreen && prefs.fullScreen)
   		localFullScreen = false;

	switch (startMode)
	{
		case log_RESULTS:
			active = true;
			if (prefs.renderer == 3)
				gos_SetScreenMode(800,600,16,0,0,0,true,localFullScreen,0,localWindow,0,localRenderer);
			else
				gos_SetScreenMode(800,600,16,prefs.renderer,0,0,0,localFullScreen,0,localWindow,0,localRenderer);

			lastMissionResult = scenarioResult;
			// 219: a network match takes no part of the campaign's result flow below: no LogisticsData init, no career debrief or
			// its save, no force group, completion, salvage or autosave. A lobby match shows its own page, then the main menu
			// (returnToMenuFromMatch); --host/--join ends the process as before.
			if ( const auto route = mc2::net::resultRoute( mc2::net::missionOrigin() ); !route.career && !route.campaign && !route.autosave )
			{
				if ( route.page )
				{
					const std::uint64_t lastTick = mc2::net::nextTick() - 1;
					mc2::net::resultPage = { true, false, false, false, mc2::net::matchOutcome( scenarioResult ),
						lastTick, matchMissionTitle( mission->getMissionFileName() ), collectMatchStats( lastTick ) };
				}
				else
					quitGame = true;
				break;
			}
			if ( !missionResults )
			{
				LogisticsData::instance->init();
				missionResults = std::make_unique_for_overwrite<MissionResults>();
				missionResults->init();
			}
			// GAMEPLAY-18.6 (career B3): a deployed career contract is debriefed by every single-player mission end (a win, a loss, an
			// abort), before the campaign's own completion below; a non-career game has no deployed contract and nothing happens.
			if ( !MPlayer && careerSettleReachable() )
				LogisticsData::instance->careerDebrief( scenarioResult == mis_PLAYER_WIN_BIG );
			// Item 1060: the end of a contract on a pack's map. The company is at home in its save: the title menu loads it and books this.
			if ( !MPlayer && mc2::career::noteEnd( LogisticsData::instance->careerTrip, PlayerFrontEnd::activeModId(), LogisticsData::instance->getCurrentMission(),
				scenarioResult == mis_PLAYER_WIN_BIG ) )
				MC2_LOG(Core, Info, "[CAREER v1] event=trip_end contract={} won={}", LogisticsData::instance->careerTrip->contract, scenarioResult == mis_PLAYER_WIN_BIG ? 1 : 0);

			if ( scenarioResult == mis_PLAYER_WIN_BIG || MPlayer )
			{
				LogisticsData::instance->removeMechsInForceGroup();
				if ( !MPlayer )
					LogisticsData::instance->setMissionCompleted( );

				if ( LogisticsData::instance->campaignOver() && !MPlayer && !LogisticsData::instance->isSingleMission() )
				{
					// A completed soak exits instead of idling at the main menu.
					if ( mc2::gate::get<"MC2_SOAK_AUTOWIN">() )
					{
						mc2::fmt::print_out("[SOAK] campaign-complete -- terminating\n");
						fflush(stdout);
						endMission(MissionEnd::CampaignOver);
						gos_TerminateApplication();
						break;
					}
					if ( missionResults->beginOwnPage( false ) )
						logisticsState = log_RESULTS;	// closeCampaign() when the page is done
					else
						closeCampaign();
				}
				else if ( LogisticsData::instance->isSingleMission() && !MPlayer )
				{
					missionBegin->beginSplash();
					logisticsState = log_SPLASH;
				}
				else
				{
			
					missionResults->begin();
					logisticsState = log_RESULTS;
				}

			}
			else if ( !justStartMission )
			{
				if ( !missionResults->beginOwnPage( true ) ) missionResults->bDone = true;
				logisticsState = log_RESULTS;
			}
			else
				quitGame = true;

			// The career debrief is saved only now: the completion, the objectives' pay and the recovered survivors above are in the save.
			if ( !MPlayer )
				LogisticsData::instance->careerDebriefSave();
			break;
		case log_SPLASH:
		{
			if (aborted) {
				if (prefs.renderer == 3)
					gos_SetScreenMode(800,600,16,0,0,0,true,localFullScreen,0,localWindow,0,localRenderer);
				else
					gos_SetScreenMode(800,600,16,prefs.renderer,0,0,0,localFullScreen,0,localWindow,0,localRenderer);

				if ( missionBegin )
					missionBegin->beginSplash();

				if ( MPlayer )
				{
					delete MPlayer;
					MPlayer = nullptr;
				}
			}

			// Logistics data must be ready for mission selection. FastFile's shared file and
			// decompression buffer require loading on the main thread to avoid corrupt reads.
			initializeLogData();


			active = TRUE;
			setLogisticsState(log_SPLASH);

			if ( !missionBegin )
			{
				ZoneScopedN("Logistics::start missionBeginInit");
				missionBegin = std::make_unique_for_overwrite<MissionBegin>();
				missionBegin->beginSplash();
				missionBegin->init();
			}

		}
		break;

		case log_ZONE:
		{
			{ ZoneScopedN("Logistics::start logisticsData.init");
			logisticsData.init();
			}
			if ( !missionBegin )
			{
				ZoneScopedN("Logistics::start missionBeginInit");
				missionBegin = std::make_unique_for_overwrite<MissionBegin>();
				missionBegin->init();
			}

			missionBegin->beginZone();
			active = TRUE;
			setLogisticsState( log_SPLASH );
			userInput->mouseOn();
			userInput->setMouseCursor( mState_NORMAL );

		}
		break;
	}
}	

//----------------------------------------------------------------------------------
void Logistics::stop (void)
{
	switch (prevState)
	{
		case log_SPLASH:
			break;
			
		case log_RESULTS:
			break;
	}
		
	active = FALSE;
}	

//----------------------------------------------------------------------------------
// The last mission is won: closing film, title menu, the campaign's end save.
void Logistics::closeCampaign (void)
{
	if ( missionResults )
		missionResults->finalWin = false;   // the final result is saved below; a later quit must not save it again
	endMission(MissionEnd::CampaignOver);
	playFullScreenVideo( LogisticsData::instance->getFinalVideo().c_str() );
	setLogisticsState(log_SPLASH);
	missionBegin->beginSplash();
	userInput->mouseOn();
	if ( !LogisticsData::instance->career.active() )	// a career's debrief save below holds the same, in the career's own file
	{
		char tmp[256];
		cLoadString( IDS_FINAL_MISSION, tmp, 255 );
		const auto notice = mc2::saveMissionResult( tmp, true );
		if ( !notice.empty() )
			mc2::pendingSaveNotice = notice;	// opened below once the final video is over
	}
	active = true;
}

//----------------------------------------------------------------------------------
long Logistics::update (void)
{
	// Published on every way out of this update, from the state it leaves: a close that comes during a video, a notice or after
	// Continue is not held back for pages that are gone.
	const AtExit publishAskable{ [this] {
		resultPagesAskable = mc2::logistics_ui::closeAskable( { logisticsState == log_RESULTS && missionResults, bMovie != nullptr, saveNoticeOpen, skipAskOpen,
			closeAsk != CloseAsk::None, missionResults && missionResults->quitNeedsAsk() } );
		if ( !resultPagesAskable )
			closeRequested = false;
	} };
	mc2::prewarm::pumpMain(4.0, bMovie ? mc2::prewarm::Screen::CampaignVideo : mc2::prewarm::Screen::Other, mission->isActive());
	//MUST do this every frame.  The movie movies will play wrong, otherwise!!

	if ( bMovie )
	{
		userInput->mouseOff();
		if (movieSkip.update(userInput->getKeyDown(KEY_SPACE) || userInput->getKeyDown(KEY_ESCAPE) || userInput->getKeyDown(KEY_LMOUSE)))
		{
			bMovie->stop();
		}

		bool result = bMovie->update();
		if (result)
		{
			if ( LogisticsData::instance->campaignOver() && !S_stricmp( bMovie->getMovieName(), "credits" ) )
			{
				missionBegin->beginSplash();
			}

			//Check if we are cinema5.  If we are, spool up the credits and play those.
			// Otherwise, same as before Mr. Sulu.  Stay with him...
			if ( !S_stricmp( bMovie->getMovieName(), "cinema5" ) )
			{
				//OLD Movie's Over.
				//Whack it.
				bMovie.reset();

				FullPathFileName path;
				path.init( moviePath, "credits", ".bik" );

				RECT movieRect;
				movieRect.top = 0;
				movieRect.left = 0;
				movieRect.right = Environment.screenWidth;
				movieRect.bottom = Environment.screenHeight;

				bMovie = std::make_unique_for_overwrite<MC2Movie>();
				movieSkip.reset();	// the held key that skipped cinema5 must not also skip the credits
				bMovie->init(path,movieRect,true);
				soundSystem->playDigitalMusic(33);
			}
			else
			{
				//Movie's Over.
				//Whack it.
				bMovie.reset();

				soundSystem->playDigitalMusic(LogisticsData::instance->getCurrentMissionTune().value_or(-1));
				userInput->mouseOn();	
			}
		}

		return logisticsState;
	}

	// A save that failed after the mission: tell the player on the first screen after it (after any video), once.
	if ( !saveNoticeOpen && !mc2::pendingSaveNotice.empty() )
	{
		LogisticsOneButtonDialog::instance()->setText( mc2::pendingSaveNotice.c_str() );
		LogisticsOneButtonDialog::instance()->begin();
		mc2::pendingSaveNotice.clear();
		saveNoticeOpen = true;
	}
	if ( saveNoticeOpen )
	{
		userInput->mouseOn();
		LogisticsOneButtonDialog::instance()->update();
		if ( LogisticsOneButtonDialog::instance()->isDone() )
			saveNoticeOpen = false;
		return logisticsState;
	}

	//Don't keep setting the mouse cursor to logistics cursor during mission!!
	if (!mission->isActive())
		userInput->setMouseCursor( mState_LOGISTICS );
	//Stop doing this every frame.  ONLY turn it on when we need to!!

	if ( missionResults && ( closeAsk != CloseAsk::None || ( closeRequested && !optionsOpen() ) ) )
	{
		auto* ask = LogisticsOKDialog::instance();
		const auto settle = [&]( bool retry ) {
			mc2::pendingSaveNotice.clear();
			if ( retry ) missionResults->retryQuitSave(); else missionResults->closeOnQuit();
			if ( mc2::pendingSaveNotice.empty() )
			{
				closeAsk = CloseAsk::None;
				quitGame = true;
				return;
			}
			mc2::pendingSaveNotice.clear();
			closeAsk = CloseAsk::SaveFailed;
			ask->setText( "The win could not be saved. Retry, or exit without saving?", "EXIT WITHOUT SAVING", "RETRY" );
			ask->begin();
		};
		if ( closeAsk == CloseAsk::None && closeRequested )
		{
			closeRequested = false;
			closeAsk = CloseAsk::Unfinished;
			closeBlocked = missionResults->quitBlocked();
			if ( closeBlocked )
				ask->setText( "Finish the pilot's specialty choice or the result page first, then exit.", "BACK", "BACK" );
			else
				ask->setText( "Salvage and promotions of this mission are not finished. Exit now?", "BACK", "EXIT" );
			ask->begin();
		}
		if ( closeAsk != CloseAsk::None )
		{
			userInput->mouseOn();
			// A click beside the box or Escape must not be EXIT WITHOUT SAVING: only the button is.
			const bool saveFailed = closeAsk == CloseAsk::SaveFailed;
			const bool escaped = saveFailed && gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED;
			ask->update( !saveFailed );
			if ( escaped )
			{
				ask->begin();	// takes the Escape answer back before its exit animation ends
				return logisticsState;
			}
			if ( !ask->isDone() )
				return logisticsState;	// the question stays over the pages until it is answered
			const bool yes = ask->getStatus() == LogisticsScreen::YES;
			if ( closeAsk == CloseAsk::Unfinished )
			{
				if ( yes && !closeBlocked ) settle( false ); else closeAsk = CloseAsk::None;
			}
			else if ( yes )
				settle( true );
			else
			{
				closeAsk = CloseAsk::None;
				quitGame = true;	// the pages' win is not saved a second time at shutdown: end() cleared it
			}
			return logisticsState;
		}
	}

	if ( logisticsState == log_RESULTS )
	{
		if ( missionResults )
			missionResults->update();

		if ( missionResults && missionResults->isDone() && !MPlayer && lastMissionResult == mis_PLAYER_WIN_BIG && LogisticsData::instance->campaignOver() && !LogisticsData::instance->isSingleMission() )
			closeCampaign();
		else if ( missionResults && missionResults->isDone() )
		{
			// 1196: after a lost mission (or an abort) of a mod's campaign, Try again or Go on. Asked before end(): the autosave end() writes
			// must hold the skip. Never without a person at the PC; a scripted soak run counts as one.
			const auto choice = mc2::shell::lossChoice( missionResults->pageBehind.get() );
			bool advance = choice == mc2::shell::LossChoice::Skip;
			if ( choice == mc2::shell::LossChoice::Ask && lastMissionResult == mis_PLAYER_LOST_BIG && !justStartMission && !MPlayer && LogisticsOKDialog::instance() &&
				 ( !gos_NoUserPresentRequested() || mc2::gate::get<"MC2_SOAK_SCRIPTED_RESULTS">() ) &&
				 LogisticsData::instance->maySkipLostMission() )
			{
				auto* ask = LogisticsOKDialog::instance();
				if ( !skipAskOpen )
				{
					ask->setText( "Mission lost. Try again, or go on to the next mission? Going on pays nothing.",
						"TRY AGAIN", "GO ON" );
					ask->begin();
					skipAskOpen = true;
				}
				userInput->mouseOn();
				ask->update();
				if ( !ask->isDone() )
					return logisticsState;	// the question stays over the results until it is answered
				skipAskOpen = false;
				advance = ask->getStatus() == LogisticsScreen::YES;
			}
			if ( advance && lastMissionResult == mis_PLAYER_LOST_BIG && LogisticsData::instance->skipLostMission() )
			{
				lastMissionResult = mis_PLAYER_DRAW;
				missionResults->afterWin = true;   // autosave advances without paying a victory
			}
			// The finished campaign's kept mission, left by Load or New campaign: it must not reach the next mission.
			if ( !MPlayer && mission && mission->isActive() )
				endMission(MissionEnd::StartAnother);
			missionResults->end();
			if ( !justStartMission && !MPlayer )
			{
					logisticsState = log_SPLASH;
					if ( !missionBegin )
					{
						missionBegin = std::make_unique<MissionBegin>();
						missionBegin->init( );
					}
					
					missionBegin->begin();

 					if ( lastMissionResult == mis_PLAYER_LOST_BIG && !MPlayer )
					{
						if ( LogisticsData::instance->skipLogistics()  )
						{
							if ( LogisticsData::instance->showChooseMission() )
								missionBegin->begin();

							else
								missionBegin->beginSplash();
						}
						else
							missionBegin->setToMissionBriefing();
					}
					else
					{
						const std::string videoName = LogisticsData::instance->getCurrentBigVideo();
						MC2_EVENT(Core, "VIDEO", 1, "event=pre_video site=won_mission name={}", videoName.empty() ? std::string_view( "none" ) : std::string_view( videoName ));

						if ( !videoName.empty() )
						{
							playFullScreenVideo( videoName.c_str() );
						}
					}
					// GAMEPLAY-18.6 (career B3): a career contract's mission returns to the main menu, where the career window settles
					// the contract and offers the next one; the campaign's own next-mission logistics wait for that launch.
					if ( LogisticsData::instance->career.phase == mc2::career::Phase::debrief && careerSettleReachable() )
						missionBegin->beginSplash();
					// A lost map of a pack goes to the title menu too, not to its briefing, from where it could be flown again until it is won.
					else if ( LogisticsData::instance->careerTrip && LogisticsData::instance->careerTrip->won )
						missionBegin->beginSplash();

			}
			else if ( MPlayer )
			{
				logisticsState = log_SPLASH;
				if ( !missionBegin )
				{
					missionBegin = std::make_unique<MissionBegin>();
					missionBegin->init( );
				}

				if ( MPlayer->hostLeft || MPlayer->commanderID < 0 )
				{
					missionBegin->beginSplash( nullptr );
					MPlayer->closeSession();
				}
				else
					missionBegin->restartMPlayer(nullptr);


				
			}
			else
				quitGame = true;
		}
	}
	//Used to start mission from command line, bypassing logistics
	else if (logisticsState == log_STARTMISSIONFROMCMDLINE)
	{
		if ( mc2::net::resultPage.continued )
			returnToMenuFromMatch();
	}
	else if ( logisticsState != log_DONE )
	{
		if ( missionBegin )
		{
			const char* pVid =  missionBegin->update();
			if ( pVid && (0 != strcmp("", pVid)) )
			{
				playFullScreenVideo( pVid );
				return logisticsState;
			}
			if ( missionBegin->readyToLoad() && !bMissionLoaded )
			{
				missionBegin->end();	//Called to clean up ABL!!

				lastMissionResult = 0;

				const int began = beginMission(nullptr, 0, nullptr);
				if (began == kLoadRefused) {
					// Back on the main menu with the reason; the next start begins a fresh load.
					missionBegin->beginSplash();
					return(logisticsState);
				}
				if (!began) {
					missionBegin->beginAtConnectionScreen();
					return(logisticsState);
				}
				bMissionLoaded = true;
			}
			if ( missionBegin->isDone() )
			{				
				logisticsState = log_DONE;
			}
		}
	}

	return(logisticsState);
}	
		
//----------------------------------------------------------------------------------
void Logistics::render (void)
{
	if (bMovie)
	{
		bMovie->render();
	}
	else if ( active )
	{
		if ( logisticsState == log_RESULTS )
		{
			// After-action screens (salvage, pilot promotion) are 800x600-era art: draw them on the centred 16:9 UI
			// canvas like every other front-end screen, not stretched over the full drawable (21:9).
			gos_SetUiCanvasActive( true );
			missionResults->render();
		}
		else if ( logisticsState == log_SPLASH && missionBegin )
			missionBegin->render();
		else if ( logisticsState == log_STARTMISSIONFROMCMDLINE && mc2::net::resultPage.visible )
			mc2::net::drawResultPage();
		if ( saveNoticeOpen )
			LogisticsOneButtonDialog::instance()->render();
		if ( skipAskOpen || closeAsk != CloseAsk::None )
			LogisticsOKDialog::instance()->render();
	}
}
