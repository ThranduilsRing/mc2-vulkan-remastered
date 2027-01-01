#ifndef LOGISTICSMISSIONINFO_H
#define LOGISTICSMISSIONINFO_H
/*************************************************************************************************\
LogisticsMissionInfo.h			: Interface for the LogisticsMissionInfo component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#ifndef ELIST_H
#endif

#include <string>
#include "mc2_czstring.h"
#include <optional>
#include <expected>
#include <functional>
#include <vector>
#include <memory>
#include "game_rules.h"
#include "economy_rules.h"
#include "dropweight_rules.h"
#include "career_home.h"
#include "campaign_extra.h"

inline constexpr int MAX_PLAYER_NAME_LENGTH = 64;

//*************************************************************************************************
class FitIniFile;
/**************************************************************************************************
CLASS DESCRIPTION
LogisticsMissionInfo:
**************************************************************************************************/
class LogisticsMissionInfo
{
	public:

		LogisticsMissionInfo();
		~LogisticsMissionInfo();
		
		
		std::expected<void, long> init( FitIniFile& file ); // init campaign
		// homeLabel: what the Load list shows for a save on the career's home campaign; nullopt = the current mission (every other save).
		void save( FitIniFile& file, const std::optional<mc2::career::SaveLabel>& homeLabel = std::nullopt );
		// init previously saved stuff. home: the base-game map of the save's career contract ("" = none) and whether it is won. The map goes into
		// the home campaign's slot before the current mission and its bought drop weight are worked out; a map that is gone leaves the
		// placeholder. The slot is completed only when the company has won THIS map, whatever the save's list says of the map before it.
		std::expected<void, long> load( FitIniFile& file, const mc2::career::HomeSlot& home = {} );


		long getAvailableMissions( const char** missions, int& numberOfEm );
		long getCurrentMissions( const char** missions, int& numberOfEm );
		// More than six open missions are listed six at a time: a page of the open ones, mandatory first. One page otherwise.
		int missionPageCount() const;
		int missionPageIndex() const { return missionPage; }
		void cycleMissionPage( int step );
		void showPageOfCurrent();	// opens the page that lists the current mission

		// Null lookup names mean empty; selection rejects null/empty names.
		bool getMissionAvailable( mc2::czstring missionName );

		bool isMissionComplete( mc2::czstring missionName );
		bool isSingleMission() const;
		bool startedAsSolo() const { return soloStart; }	// setSingleMission started it; a campaign start or load clears it

		std::expected<void, long> setNextMission( mc2::czstring missionName );
		// Like setNextMission but searches ALL groups/stages (setNextMission only
		// searches the current stage). Used by the headless boot driver
		// (MC2_BOOT_TO_MISSION) to jump to any mission for logistics/icon capture
		// without campaign progression. Sets currentStage + currentMission.
		std::expected<void, long> setMissionAnyStage( mc2::czstring missionName );
		// pay = false completes the mission without its own C-Bills: a lost mission that is skipped (skipMission) pays nothing.
		void setMissionComplete( bool pay = true );

		// A lost mission may be left for the next one (item 1196). False when there is nothing to go on to: the last mission of the last
		// stage, no current mission, a solo mission, a match, the career's home campaign.
		bool				canSkipMission() const;
		// Marks the current mission complete without a win and without pay, and notes it in getSkippedMissions(); false = refused, nothing changed.
		bool				skipMission();
		// The missions skipped so far: file names without ".fit", in the order skipped. The save lists them only when there are any.
		const std::vector<std::string>&	getSkippedMissions() const { return skippedMissions; }
		// Called when a mission begins: the first attempt of a mission notes how many purchase files the campaign holds, and a retry keeps that
		// note until a win or a skip. skipMission() takes back every file added after it (the objectives' technology is a reward, and a skip
		// pays nothing). Loading a save forgets the note.
		void				markPurchaseFilesAtMissionStart();

		// The career's home campaign (data/campaign/mc2career.fit): its first slot is replaced in place by the contract's map. Roster, C-Bills and
		// the second (hidden) slot stay, so the campaign is never a solo mission and never over. Refused, with nothing changed, on any other
		// campaign and for a file the briefing cannot read.
		bool isHomeCampaign() const;
		std::expected<void, long> setContractMission( const std::string& missionFileName );
		bool contractIs( std::string_view missionFileName ) const;	// the home campaign's first slot holds this map
		// The current stage offers this mission: listed, not completed, not hidden (getMissionAvailable ignores hidden).
		bool isMissionOpen( mc2::czstring missionName ) const;
		// The mission's file opens and has every text readMissionInfo stops the game on when it is missing.
		static bool missionReadable( const std::string& missionFileName );
		void clearDropWeight() { dropWeight = {}; }	// the mission it was bought for is over (lost): nothing is left to refund

		std::optional<long> getCurrentLogisticsTuneId();

		long getCurrentMissionId();
		
		const std::string& getCurrentPurchaseFile() const;
		// The named PurchaseFile of a mission in the current group; empty when it names none or is unknown.
		std::string getMissionPurchaseFile( mc2::czstring missionName ) const;
		const std::string& getCurrentMission() const { return currentMissionName; }
		const std::string& getLastMission() const { return lastMissionName; }

		// The text getters return a copy and an EMPTY string for "there is none" (no group, no key, nothing assigned): every caller only asks whether
		// there is text, and a copy can never dangle after clear().
		long				getCurrentDropWeight() const;
		std::string			getCurrentVideo() const;
		std::string			getCurrentOperationFile() const;
		std::string			getCurrentMissionDescription() const;
		std::string			getCurrentMissionFriendlyName() const;
		std::string			getMissionFriendlyName( mc2::czstring missionName ) const;
		std::string			getCurrentABLScriptName() const;

		int					getCurrentRP() const;
		int					getCBills() const { return CBills; }
		void				incrementCBills(int amount) { CBills += amount; }
		void				decrementCBills(int amount) { CBills -= amount; }
		// Bought drop weight applies to the current mission only (dropweight::Ledger reads empty in any other mission).
		int					getDropWeightPurchases() const { return dropWeight.countFor( currentMissionName ); }
		void				addDropWeightPurchase( long price ) { CBills += dropWeight.add( currentMissionName, price ); }	// a ledger left from another mission is refunded
		long				refundDropWeightStep() { return dropWeight.refundLast( currentMissionName ); }

		const std::string& 	getCampaignName( ) const { return campaignName; }
		const std::string&	getCampaignDisplayName() const { return campaignDisplayName; }
		// [Linear] of the campaign file (docs/campaign-shell.md): rules of an original that MC2 does not have. All off without the block.
		// SaveExtra allows the save block of campaign_extra.h; damage, wounds and stock need it and are off without it.
		struct Linear
		{
			bool vehiclesOnce = false, saveExtra = false, damage = false, wounds = false, stock = false;
			bool packageLab = false;  // Count loose weapons separately, retain package mounts and mass rules.
			bool partStore = false;   // PartStore: the company has a store of parts and a 'Mech takes any part its weight allows (needs SaveExtra)
			bool keepLastUnit = false;         // KeepLastUnit: the last unit cannot be sold (packageLab counts as on)
			bool archiveWhenFinished = false;  // ArchiveWhenFinished: a save of a finished campaign is an archive and is not continued
			std::string startParts;   // StartParts = "2 SR Missile Pack, 1 Laser": what the store holds at the start of the campaign
			long bonusPer5Tons = 0, healRested = 0, healUsed = 0;
			mc2::extra::Rates repair;
		};
		const Linear&		linear() const { return linearRules; }
		bool				keepsLastUnit() const { return linearRules.keepLastUnit || linearRules.packageLab; }
		int					getPlaces() const;		// drop places of the current mission, at most 12

		// The game rules this campaign / skirmish plays under (code/game_rules.h). clear() resets them to today's behaviour; load() restores
		// them from the optional [GameRules] block; LogisticsData seeds them from options.cfg at campaign / skirmish start.
		const mc2::rules::GameRules& getRules() const { return rules; }
		bool				rulesHadAi() const { return rulesHaveAi; }
		mc2::rules::WeaponSupply weaponSupply;
		void				setRules( const mc2::rules::GameRules& r ) { rules = r; mc2::rules::sanitize( rules ); }

		bool				campaignOver() const;
		// The loaded save's Group was at or past the number of groups: the campaign was finished. load() clamps the group, so this is the only trace.
		bool				savedCampaignFinished() const { return finishedAtLoad; }
		// The file names of the last group's missions (empty without a campaign).
		std::vector<std::string> lastGroupMissionNames() const;

		// The group's pre-video, once: the first call after the group starts returns its name and every later call returns empty.
		std::string			getCurrentBigVideo() const;
		std::string			getFinalVideo() const;

		void				setMultiplayer();
		void				setPurchaseFile( mc2::czstring fileName );

//		long				getMaxTeams() const { return maxTeams; }
//		long				getMaxPlayers() const { return maxPlayers; }

		int					getAdditionalPurachaseFiles( const char** list, long& maxCount );
		// Every mission's purchase file across ALL campaign stages/groups
		// (campaign-wide, deduped). Used by MC2_PURCHASE_ALL to unlock the union
		// of all mechs the campaign ever offers, not just the current mission's.
		long				getAllPurchaseFiles( const char** list, long& maxCount );
		std::vector<std::string>	purchaseFilesOf( long stage ) const;	// each file once
		long				stage() const { return groups ? std::min( currentStage, groupCount - 1 ) : -1; }
		// A null filename is ignored.
		void				addBonusPurchaseFile( mc2::czstring fileName ); // extra bonus

		bool				skipLogistics();
		void				setSkipLogistics(bool skip);
		bool				showChooseMission();

		bool				skipPilotReview();
		bool				skipSalvageScreen();
		bool				skipPurchasing();

		void				setSingleMission( mc2::czstring pName );

		bool				canHaveSalavageCraft();
		bool				canHaveRepairTruck();
		bool				canHaveScoutCopter();
		bool				canHaveArtilleryPiece();
		bool				canHaveAirStrike();
		bool				canHaveSensorStrike();
		bool				canHaveMineLayer();
		bool				getVideoShown();
		void				setVideoShown();

		long				getCurrentMissionNumber()
		{
			return currentMission;
		}

		void				setCurrentMissionNumber(long cMission)
		{
			currentMission = cMission;
		}


	
	private:

	
		class MissionInfo
		{
		public:
			~MissionInfo();
			std::string missionDescriptiveName;
			std::string fileName;
			std::string description;
			std::string purchaseFileName;
			bool purchaseFileNamed = false;
			std::string videoName;
			// A flag the campaign file does not set is false; the readers apply the defaults of the keys they find missing.
			bool mandatory = false;
			bool completePrevious = false;
			bool completed = false;
			long resourcePoints = 0;
			long additionalCBills = 0;
			long dropWeight = 0;
			bool playLogistics = false;
			bool playSalvage = false;
			bool playPilotPromotion = false;
			bool playPurchasing = false;
			bool playMissionSelection = false;
			bool hidden = false;
			bool enableSalavageCraft = false;
			bool enableRepairTruck = false;
			bool enableScoutCopter = false;
			bool enableArtilleryPiece = false;
			bool enableAirStrike = false;
			bool enableSensorStrike = false;
			bool enableMineLayer = false;
			long places = 0;	// 0 = all twelve
		};	

		// Both lists are filled while a campaign loads (and additionalPurchaseFiles when a purchase file is added) and never erased from; the pointees are
		// owned by the destructor path (clear()). Order is load order.
		using MISSION_LIST = std::vector<std::unique_ptr<MissionInfo>>;
		using FILE_LIST = std::vector<std::unique_ptr<char[]>>;


		class MissionGroup
		{
		public:
			long numberToBeCompleted = -1;
			std::string videoFileName;
			std::string operationFileName;
			std::string bigVideoName;
			std::string ablBrainName;
			long logisticsTuneId = 0;
			MISSION_LIST infos;
			bool	bigVideoShown = false;
			bool	videoShown = false;

			// The record at `index`, or nullptr when the index is not one of this group's missions: the way to read an index a campaign save supplies.
			MissionInfo* at( long index ) const
			{
				return ( index >= 0 && index < std::ssize( infos ) ) ? infos[static_cast<size_t>( index )].get() : nullptr;
			}

			// The record at an index the campaign state itself holds (currentMission). currentMission is -1 before a mission is chosen, so the index is
			// not always a position of this group: an out-of-range index logs once and yields an all-default record, never a read outside `infos`.
			MissionInfo* mission( long index ) const;

			// What mission() hands back for an index outside the group; writes to it are discarded with the group. It is ONE record per group that every out-of-range
			// mission() call resets, so a pointer to it is valid only until the next mission() call on this group; do not keep two of them.
			mutable MissionInfo outOfRange;
			mutable bool outOfRangeLogged = false;
		};


		// DATA

		std::string				campaignName;
		std::string				campaignDisplayName;
		std::string				playerName;
		std::string				currentMissionName;
		std::string				finalVideoName;
		Linear					linearRules;
		long					currentStage;
		long					currentMission;

		long					lastStage;
		long					lastMission;
		std::string				lastMissionName;

		std::unique_ptr<MissionGroup[]>			groups;
		long					groupCount;

		long					CBills;
		int						missionPage = 0;	// which six of a long open list getCurrentMissions shows
		long					creditedAllowance = 0;	// the current mission's AdditionalCBills that CBills holds: only this is taken back when another mission is picked
		mc2::rules::GameRules	rules;
		bool					finishedAtLoad = false;	// load() saw a Group at or past groupCount
		bool					rulesHaveAi = false;	// the loaded save recorded the AI mode
		dropweight::Ledger		dropWeight;	// bought +5 t steps for one mission; saved only when > 0
		long					purchaseFilesAtMissionStart = -1;	// size of additionalPurchaseFiles at the first attempt of missionAddedFor; -1 = unknown
		std::string				missionAddedFor;
		std::vector<std::string>	skippedMissions;	// file names without ".fit", in the order skipped; saved only when there are any

		void					clear();
		bool					bMultiplayer;
		bool					soloStart = false;

		FILE_LIST				additionalPurchaseFiles;

		std::optional<std::reference_wrapper<MissionInfo>> getPreviousMission();
		void readMissionInfo( FitIniFile& file, LogisticsMissionInfo::MissionInfo* pInfo );




		// HELPER FUNCTIONS

};


//*************************************************************************************************
#endif  // end of file ( LogisticsMissionInfo.h )
