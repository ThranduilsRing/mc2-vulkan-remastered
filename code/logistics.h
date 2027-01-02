//******************************************************************************************
// logistics.h - This file contains the logistics class header
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef LOGISTICS_H
#define LOGISTICS_H
//----------------------------------------------------------------------------------
// Include Files
#ifndef MCLIB_H
#include"mclib.h"
#endif

#ifndef MC2movie_H
#include"mc2movie.h"
#endif

#include"logisticsdata.h"
#include"movie_skip_gate.h"
#include <memory>

//----------------------------------------------------------------------------------
// Macro Definitions
inline constexpr int log_DONE = 0;
inline constexpr int log_STARTMISSIONFROMCMDLINE = 1;
inline constexpr int log_SPLASH = 2;
inline constexpr int log_RESULTS = 3;
inline constexpr int log_ZONE = 4;

class MissionResults;
class MissionBegin;


//----------------------------------------------------------------------------------
class Logistics
{
	protected:
	
		
		bool							active;						//Am I currently in control?
		
		long							logisticsState;
		long							prevState;					//Used to cleanup previous state
		
		LogisticsData					logisticsData;

		
		std::unique_ptr<MissionResults>					missionResults;
		std::unique_ptr<MissionBegin>					missionBegin;
	
	public:
	
		Logistics (void);
		
		~Logistics (void);
		
		void init (void);
		
		void destroy (void);
		// Frees the ABL modules the front end holds; the shutdown calls it before Mission::destroy closes ABL (BUGS row 76).
		void releaseAblModules (void);
		
		void initSplashScreen (char *screenFile, char *artFile);
		void destroySplashScreen (void);
		
		void start (long logState);		//Actually Starts execution of logistics in state Specified
		bool initObjectiveFixture(mc2::czstring missionName);
		void stop (void);				//Guess what this does!
				
		long update (void);
		
		void render (void);

		void setResultsHostLeftDlg( mc2::czstring pName );
		// A mod-layer switch at the main menu (code/mainmenu.cpp): every front-end screen that points into the logistics catalog goes
		// before the catalog reloads from the new layers and is built again after it.
		void dropScreensForModLayers (void);
		void buildScreensForModLayers (void);
		// 219: a lobby match starts (mechcmd2_frame.cpp): keep the loaded campaign's ledger, which the match's mission shares.
		void keepCampaignForMatch (void);
		// 219: after a match (its result page's Continue; 227: after a stop) the main menu, with the campaign as it was before the
		// match. Not start(log_SPLASH): its initializeLogData takes the force group out of the loaded campaign.
		void returnToMenuFromMatch (void);

		void setLogisticsState (long state)
		{
			prevState = logisticsState;
			logisticsState = state;
		}

		MissionBegin *getMissionBegin (void)
		{
			return missionBegin.get();
		}

		static int _stdcall beginMission( void*, int, void*[] );
		static constexpr int kLoadRefused = -1;		// beginMission: a solo load ended with a reason (mc2::pendingSaveNotice), the menu is next

		int DoBeginMission();
		void playFullScreenVideo( mc2::czstring fileName );

		std::unique_ptr<MC2Movie>	bMovie;
		MovieSkipGate				movieSkip;


	private:

		

		void closeCampaign (void);
		void initializeLogData();
		bool		bMissionLoaded;
		bool objectiveFixture = false;
		long		lastMissionResult;
		bool skipAskOpen = false;		// 1196: the question after a lost mission of a mod's campaign (Try again / Go on) stands over log_RESULTS
};

extern Logistics *logistics;
//----------------------------------------------------------------------------------
#endif
