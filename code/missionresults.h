#ifndef MISSIONRESULTS_H
#define MISSIONRESULTS_H
/*************************************************************************************************\
MissionResults.h			: Interface for the MissionResults component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

//*************************************************************************************************

/**************************************************************************************************
CLASS DESCRIPTION
MissionResults:
**************************************************************************************************/

#include"asystem.h"
#include"alistbox.h"
#include"mpstats.h"
#include <memory>


class SalvageMechScreen;
class MechIcon;
class BattleMech;
class PilotReviewScreen;
class LogisticsScreen;

class MissionResults
{
	public:

		MissionResults();
		~MissionResults();

		void init();

		void update();
		void render();

		void begin();
		bool beginOwnPage( bool lost );	// a lost or the last mission: the campaign's own result page, false = it has none
		void end();
		void closeOnQuit();
		bool quitBlocked() const;	// a specialty pick or the campaign's own result page is open: closing now would lose what only it settles
		bool quitNeedsAsk() const;	// the result pages hold a win that closing now would settle without the player
		void retryQuitSave();		// the save closeOnQuit tried and failed, once more, without settling anything twice
		bool isDone(){ return bDone; }

		void setHostLeftDlg( const char* pName );

		//Tutorial - Used to play Voice Over, first time in!!
		// THIS must be added to savegame!!
		//
		static bool FirstTimeResults;	

	private:

		std::unique_ptr<SalvageMechScreen>		pSalvageScreen;
		std::unique_ptr<PilotReviewScreen>		pPilotScreen;
		std::unique_ptr<LogisticsScreen>		pShellScreen;	// the campaign's own result page, shown before ours (campaign_shell.h)
		std::unique_ptr<LogisticsScreen>		pageBehind;		// a lost mission's page, kept drawn under the "Try again or go on" question until end()
		bool					lostPage = false;
		int						shellFrames = 0;	// soak: frames the result page has been up
		MPStats					mpStats;
		bool					bDone;
		bool					bPilotStarted;
		bool					afterWin = false;	// begin() ran: the results of a win, not of a loss
		bool					finalWin = false;	// a won last mission's pages: closing saves the campaign's final result
		bool					quitAfterWin = false;	// afterWin/finalWin as closeOnQuit found them: end() clears both, a retry needs them back
		bool					quitFinalWin = false;
		void					saveOnQuit();

		friend class Logistics;

};





//*************************************************************************************************
#endif  // end of file ( MissionResults.h )
