// LogisticsMissionInfo: available / current mission lists, mission selection and completion.
// Declared in the class headers; shared names in logisticsmissioninfo_internal.h.
#include "logisticsmissioninfo_internal.h"
#include "career_content.h"
#include "mc2fmt.h"
#include "mc2str.h"
#include "utils/mc2log.h"
#include <algorithm>

namespace {
// MAX_MISSIONS_IN_GROUP in missionselectionscreen.h: the stock operation page has six mission markers.
constexpr int kMaxMissionsShown = 6;
}

long LogisticsMissionInfo::getAvailableMissions( const char** missions, int& numberOfEm )
{
	if ( !groups || currentStage < 0 || currentStage >= groupCount )
	{
		numberOfEm = 0;
		return 0;
	}

	MissionGroup* pGroup = &groups[currentStage];

	int count = 0;
	int maxOut = numberOfEm;

	auto iter = pGroup->infos.begin();
	while ( iter != pGroup->infos.end() )
	{
		if ( !(*iter)->completed && !(*iter)->hidden )
		{
			if ( count < maxOut )
			{
				// A pointer into a mission record that stays alive until clear().
				missions[count] = (*iter)->fileName.c_str();
			}

			count++;

		}
		iter++;
	}

	numberOfEm = count;

	if ( count > maxOut )
	{
		return NEED_BIGGER_ARRAY;
	}

	return 0;
}

int LogisticsMissionInfo::missionPageCount() const
{
	if ( !groups || currentStage < 0 || currentStage >= groupCount )
		return 1;
	int open = 0;
	for ( const auto& info : groups[currentStage].infos )
		if ( !info->hidden && !info->completed )
			++open;
	return open > kMaxMissionsShown ? ( open + kMaxMissionsShown - 1 ) / kMaxMissionsShown : 1;
}

void LogisticsMissionInfo::showPageOfCurrent()
{
	missionPage = 0;
	if ( missionPageCount() < 2 )
		return;
	// The order getCurrentMissions pages in: open missions, mandatory first, each in the author's order.
	std::vector<const MissionInfo*> open;
	for ( const auto& info : groups[currentStage].infos )
		if ( !info->hidden && !info->completed )
			open.push_back( info.get() );
	std::ranges::stable_partition( open, []( const MissionInfo* m ) { return m->mandatory; } );
	for ( size_t i = 0; i < open.size(); ++i )
		if ( mc2::str::iequals( mc2::str::erase_first( open[i]->fileName, ".fit" ), currentMissionName ) )
		{
			missionPage = static_cast<int>( i ) / kMaxMissionsShown;
			return;
		}
}

void LogisticsMissionInfo::cycleMissionPage( int step )
{
	const int pages = missionPageCount();
	missionPage = pages > 1 ? ( ( missionPage + step ) % pages + pages ) % pages : 0;
}

long LogisticsMissionInfo::getCurrentMissions( const char** missions, int& numberOfEm )
{
	if ( !groups || currentStage < 0 || currentStage >= groupCount )
	{
		numberOfEm = 0;
		return 0;
	}

	MissionGroup* pGroup = &groups[currentStage];

	const int maxOut = missions ? numberOfEm : 0;   // callers ask for the count first, with no array
	std::vector<const MissionInfo*> shown;
	for ( const auto& info : pGroup->infos )
		if ( !info->hidden )
			shown.push_back( info.get() );

	if ( std::ssize( shown ) > kMaxMissionsShown )
	{
		const int pages = missionPageCount();
		// The page has six markers: open missions first (a mandatory one is never left out), then finished ones, each in the author's order.
		const auto rank = []( const MissionInfo* m ) { return m->completed ? 2 : ( m->mandatory ? 0 : 1 ); };
		std::vector<const MissionInfo*> byRank = shown;
		std::stable_sort( byRank.begin(), byRank.end(), [&]( const MissionInfo* a, const MissionInfo* b ) { return rank( a ) < rank( b ); } );
		if ( pages > 1 )
		{
			// Open missions only, a page of six each; the finished ones are not paged through.
			const int open = static_cast<int>( std::ranges::count_if( shown, []( const MissionInfo* m ) { return !m->completed; } ) );
			const int first = ( missionPage % pages ) * kMaxMissionsShown;
			byRank.erase( byRank.begin() + std::min( open, first + kMaxMissionsShown ), byRank.end() );
			byRank.erase( byRank.begin(), byRank.begin() + first );
		}
		else
			byRank.resize( kMaxMissionsShown );
		std::vector<const MissionInfo*> kept;
		for ( const MissionInfo* m : shown )
			if ( !m->completed && std::find( byRank.begin(), byRank.end(), m ) != byRank.end() )
				kept.push_back( m );
		for ( const MissionInfo* m : shown )
			if ( m->completed && std::find( byRank.begin(), byRank.end(), m ) != byRank.end() )
				kept.push_back( m );
		shown = std::move( kept );
	}

	const int count = static_cast<int>( shown.size() );
	numberOfEm = count;

	int written = 0;
	for ( const MissionInfo* info : shown )
		if ( written < maxOut )
			missions[written++] = info->fileName.c_str();

	if ( count > maxOut )
	{
		return NEED_BIGGER_ARRAY;
	}

	return 0;
}
std::expected<void, long> LogisticsMissionInfo::setNextMission( mc2::czstring missionName )
{
	if ( !missionName || !strlen( missionName ) )
		return std::unexpected(-1L);
	if ( bMultiplayer )
	{
			const std::string path = std::string( missionPath ) + missionName + ".fit";

			currentMission = 0;
			currentStage = 0;
			MissionInfo* pInfo = groups[0].mission(0);
				
			pInfo->fileName = missionName;
			pInfo->completed = 0;
			pInfo->playPurchasing = true;

			currentMissionName = missionName;
			
				
			FitIniFile missionFile;
			
			if ( NO_ERR != missionFile.open( path.c_str() ) )
			{
				char errorStr[256];
				mc2::fmt::to_buf(errorStr, "couldn't open file {}", mc2::fmt::safe(missionName));
				Assert( 0, 0, errorStr );
				return std::unexpected(-1L);
			}

			readMissionInfo( missionFile, pInfo );
	
//			result = missionFile.readIdLong( "MaximumNumberOfTeams", maxTeams );
//			result = missionFile.readIdLong( "MaximumNumberOfPlayers", maxPlayers );
			
			MC2Player* pPlayerInfo =MPlayer->getPlayerInfo( MPlayer->commanderID );;
			if ( pPlayerInfo )
			{
				pInfo->resourcePoints = MPlayer->missionSettings.resourcePoints;
				pInfo->additionalCBills = pPlayerInfo->cBills;
				// need to put dropweight in here as sooon as we have it
				
			}

			pInfo->dropWeight = MPlayer->missionSettings.dropWeight;
			missionFile.close();	

			CBills = pInfo->additionalCBills;
			creditedAllowance = 0;

			pInfo->enableAirStrike = MPlayer->missionSettings.airStrike;
			pInfo->enableArtilleryPiece = MPlayer->missionSettings.guardTower;
			pInfo->enableRepairTruck = MPlayer->missionSettings.repairVehicle;
			pInfo->enableSensorStrike = MPlayer->missionSettings.sensorProbe;
			pInfo->enableScoutCopter = MPlayer->missionSettings.scoutCopter;
			pInfo->enableMineLayer = MPlayer->missionSettings.mineLayer;
			pInfo->enableSalavageCraft = MPlayer->missionSettings.recoveryTeam;
	}
	else
	{
		if ( !groups || currentStage < 0 || currentStage >= groupCount )
			return std::unexpected(INVALID_MISSION);
		MissionGroup* pGroup = &groups[currentStage];

		int count = 0;
		bool bFound = 0;

		auto iter = pGroup->infos.begin();
		while ( iter != pGroup->infos.end() )
		{
			if ( !(*iter)->hidden && mc2::str::iequals( (*iter)->fileName, missionName ) )
			{
				bFound = 1;
			
				if ( (*iter)->completed )
				{
					return std::unexpected(MISSION_ALREADY_DONE);
				}
				else
				{
					if ( (*iter)->purchaseFileNamed )
					{
						FitIniFile purchaseFile;
						if ( NO_ERR != purchaseFile.open( (*iter)->purchaseFileName.c_str() ) )
							MC2_LOG(Io, Error, "campaign: mission {} names purchase file {} which cannot be opened; playing with an empty shop", (*iter)->fileName, (*iter)->purchaseFileName);
					}
					CBills -= creditedAllowance;   // only what selection put into the balance: advancing names a mission without paying it
		
					// drop weight bought for the mission being left is given back, like its additional C-Bills above
					std::string nextName = mc2::str::erase_first( (*iter)->fileName, ".fit" );
					if ( nextName != currentMissionName )
						CBills += dropWeight.refund( currentMissionName );

					currentMission = count;
					currentMissionName = std::move( nextName );
					creditedAllowance = (*iter)->additionalCBills;
					CBills += creditedAllowance;
				}

				break;
			}
			count++;
			iter++;
		}

		if ( !bFound )
			return std::unexpected(INVALID_MISSION);
	}

	

	return {};

}

std::expected<void, long> LogisticsMissionInfo::setMissionAnyStage( mc2::czstring missionName )
{
	// Cross-stage variant of setNextMission for the headless boot driver: find the
	// mission by FileName across ALL groups (not just the current stage) and set
	// currentStage + currentMission so its logistics/purchase screen loads, with no
	// campaign-progression requirement. Ignores the completed gate on purpose.
	if ( !missionName || !strlen( missionName ) )
		return std::unexpected(-1L);
	for ( long s = 0; s < groupCount; s++ )
	{
		MissionGroup* pGroup = &groups[s];
		long count = 0;
		for (auto & info : pGroup->infos)
		{
			if ( mc2::str::iequals( info->fileName, missionName ) )
			{
				currentStage = s;
				currentMission = count;
				creditedAllowance = 0;
				currentMissionName = mc2::str::erase_first( info->fileName, ".fit" );
				return {};
			}
			count++;
		}
	}
	return std::unexpected(INVALID_MISSION);
}

void LogisticsMissionInfo::setSingleMission( mc2::czstring missionFileName )
{
	clear();
	campaignName.clear();   // a skirmish save must not carry the last campaign's file name
	bMultiplayer = true;
	soloStart = true;
	groups = std::make_unique_for_overwrite<MissionGroup[]>(1);

	currentStage = 0;

	auto info = std::make_unique<MissionInfo>();
	MissionInfo* pInfo = info.get();
	groups[0].infos.push_back( std::move(info) );

	groups[0].operationFileName = "MCL_CM_Op1_1.fit";
	groups[0].ablBrainName = "";
	groups[0].bigVideoName = "";
	groups[0].bigVideoShown = true;
	groups[0].logisticsTuneId = 0;
	groups[0].numberToBeCompleted = 1;
	groups[0].videoFileName = "";

	groupCount = 1;


	
	const std::string path = std::string( missionPath ) + mc2::str::from_c( missionFileName ) + ".fit";

	currentMission = 0;
	currentStage = 0;
		
	pInfo->fileName = mc2::str::from_c( missionName );
	pInfo->completed = 0;
	pInfo->playMissionSelection = 0;
	pInfo->playPurchasing = true;
	// A solo mission runs the mech bay and pilot screens, so it must load the player's lance; a false flag (the MissionInfo default since
	// ffc879042) made beginMission take the quickstart path and spawn the mission's authored default lance instead.
	pInfo->playLogistics = true;
	pInfo->playSalvage = 0;
	pInfo->playPilotPromotion = 0;

	currentMissionName = mc2::str::from_c( missionFileName );
	
		
	FitIniFile missionFile;
	
	if ( NO_ERR != missionFile.open( path.c_str() ) )
	{
		char errorStr[256];
		mc2::fmt::to_buf(errorStr, "couldn't open file {}", mc2::fmt::safe(missionName));
		Assert( 0, 0, errorStr );
		return;
	}


	readMissionInfo( missionFile, pInfo );

	if ( !pInfo->additionalCBills )
		pInfo->additionalCBills = 1200 * pInfo->dropWeight + 100000;
	CBills = pInfo->additionalCBills;
	creditedAllowance = 0;
	
}

bool LogisticsMissionInfo::isHomeCampaign() const
{
	return groups && !bMultiplayer && mc2::career::campaignStem( campaignName ) == mc2::career::homeCampaign;	// a multiplayer start keeps the last name
}

std::expected<void, long> LogisticsMissionInfo::setContractMission( const std::string& missionFileName )
{
	if ( !isHomeCampaign() || groups[0].infos.empty() || !missionReadable( missionFileName ) )
		return std::unexpected(INVALID_MISSION);

	const std::string path = std::string( missionPath ) + missionFileName + ".fit";
	FitIniFile missionFile;
	if ( NO_ERR != missionFile.open( path.c_str() ) )
		return std::unexpected(INVALID_MISSION);

	// The slot keeps its purchase file and Play flags from the campaign file; the map brings everything else.
	MissionInfo next = *groups[0].infos[0];
	next.fileName = missionFileName;
	next.videoName.clear();
	next.completed = false;
	next.hidden = false;
	next.resourcePoints = 0;
	readMissionInfo( missionFile, &next );
	next.additionalCBills = 0;	// the contract pays: setNextMission and setMissionComplete would add the map's own stipend (350,000 on mc2_m09)

	std::string nextName = mc2::str::erase_first( missionFileName, ".fit" );
	if ( dropWeight.mission != nextName )
		CBills += dropWeight.refund( dropWeight.mission );	// bought for the contract that is left
	*groups[0].infos[0] = std::move( next );
	currentStage = 0;
	currentMission = 0;
	creditedAllowance = 0;   // the contract slot pays nothing
	currentMissionName = std::move( nextName );
	return {};
}

bool LogisticsMissionInfo::contractIs( std::string_view missionFileName ) const
{
	return isHomeCampaign() && !groups[0].infos.empty() && mc2::str::iequals( groups[0].infos[0]->fileName, missionFileName );
}

bool LogisticsMissionInfo::isMissionOpen( mc2::czstring missionName ) const
{
	if ( !groups || currentStage < 0 || currentStage >= groupCount )
		return false;
	const std::string wanted = mc2::str::from_c( missionName );
	for ( const auto& info : groups[currentStage].infos )
		if ( mc2::str::iequals( info->fileName, wanted ) )
			return !info->completed && !info->hidden;
	return false;
}

long LogisticsMissionInfo::getCurrentMissionId( )
{
	// The id is the mission's place in the stock campaign, for a pilot's list of medals: a contract has no such place.
	if ( isHomeCampaign() )
		return -1;

	long missionId = 0;
	for (long i=0;i<=lastStage;i++)
	{
		MissionGroup* pGroup = &groups[i];

		if (i == lastStage)
		{
			missionId += lastMission;
		}
		else
		{
			long count = 0;
			auto iter = pGroup->infos.begin();
			while ( iter != pGroup->infos.end() )
			{
				count++;
				iter++;
			}

			missionId += count;
		}
	}

	return missionId;
}

void LogisticsMissionInfo::setMissionComplete( bool pay )
{
	if ( currentStage >= groupCount )
	{
		return;
	}

	purchaseFilesAtMissionStart = -1;	// won or skipped: what its objectives unlocked is settled
	missionAddedFor.clear();

	//Needed to tell pilots which mission they just completed.
	lastStage = currentStage;
	lastMission = currentMission;
	lastMissionName = currentMissionName;
	dropWeight = {};	// bought drop weight was for the mission just finished
	creditedAllowance = 0;	// the mission now named is not paid until it is picked
	missionPage = 0;

	MissionGroup* pGroup = &groups[currentStage];
	if ( pay && pGroup && currentMission > -1 )	// a skipped mission (skipMission) leaves its C-Bills unpaid
	{
		CBills += pGroup->mission(currentMission)->additionalCBills;
	}
	int count = 0;
	int numberCompleted = 0;
	bool bAllMandatoryCompleted = 1;
	int nextAvailableMission = -1;

	// figure out whether to go to the next stage orn not
	auto iter = pGroup->infos.begin();
	while ( iter != pGroup->infos.end() )
	{
		if ( currentMission == count )
		{
			(*iter)->completed = 1;
		}
		if ( (*iter)->completed )
		{
			numberCompleted ++;
		}
		else 
		{
			if ( nextAvailableMission == -1 )
				nextAvailableMission = count;

			if ( (*iter)->mandatory )
				bAllMandatoryCompleted = 0;
		}
				
		count++;
		iter++;
	}

	if ( numberCompleted >= pGroup->numberToBeCompleted  )
	{
		if ( bAllMandatoryCompleted )
		{
			currentStage++;
			currentMission = 0;
		}
		else 
		{
			auto iter = pGroup->infos.begin();
			while ( iter != pGroup->infos.end() )
			{
				if ( (*iter)->hidden ) // use the hidden video file name for this
				{
					if ( !(*iter)->videoName.empty() )
					{
						pGroup->videoFileName = (*iter)->videoName;
						pGroup->videoShown = 0;
					}
				}
				(*iter)->hidden = 0;
				iter++;
			}
			currentMission = nextAvailableMission;
		}
	}
	else
	{
		gosASSERT( nextAvailableMission != -1 );
		currentMission = nextAvailableMission;
	}

	if ( currentStage < groupCount )
	{
		auto& group = groups[currentStage];
		// Check after the reveal, including the first mission of a new group.
		if ( group.mission(currentMission)->hidden )
		{
			const auto open = std::ranges::find_if( group.infos, []( const auto& m ) { return !m->hidden && !m->completed; } );
			if ( open != group.infos.end() )
				currentMission = static_cast<long>( open - group.infos.begin() );
		}
		currentMissionName = group.mission(currentMission)->fileName;
	}
}

void LogisticsMissionInfo::markPurchaseFilesAtMissionStart()
{
	if ( !mc2::str::iequals( missionAddedFor, currentMissionName ) )	// a retry of the same mission keeps the note, another mission starts a new one
	{
		purchaseFilesAtMissionStart = static_cast<long>( std::ssize( additionalPurchaseFiles ) );
		missionAddedFor = currentMissionName;
	}
}

bool LogisticsMissionInfo::canSkipMission() const
{
	if ( !groups || bMultiplayer || isHomeCampaign() || currentStage < 0 || currentStage >= groupCount || currentMission < 0 )
		return false;
	const MissionGroup& group = groups[currentStage];
	if ( !group.at( currentMission ) )
		return false;
	if ( currentStage + 1 < groupCount )
		return true;	// the next stage waits

	// The last stage: as after a win, it ends when enough missions are done and no mandatory one is left. A skip must leave something to go on to.
	long done = 0, index = 0;
	bool mandatoryLeft = false, openLeft = false;
	for ( const auto& info : group.infos )
	{
		if ( index++ == currentMission || info->completed )
			done++;
		else
		{
			openLeft = true;
			if ( info->mandatory )
				mandatoryLeft = true;
		}
	}
	return openLeft && ( done < group.numberToBeCompleted || mandatoryLeft );
}

bool LogisticsMissionInfo::skipMission()
{
	if ( !canSkipMission() )
		return false;
	const std::string name = mc2::str::erase_first( currentMissionName, ".fit" );
	if ( !name.empty() && std::ranges::find( skippedMissions, name ) == skippedMissions.end() )
		skippedMissions.push_back( name );
	// The lost mission's objectives may have unlocked parts, on this attempt or an earlier one: a skip pays no bonus tech. The list only grows
	// during a mission, so what the first attempt found is the front of it.
	if ( purchaseFilesAtMissionStart >= 0 && purchaseFilesAtMissionStart < std::ssize( additionalPurchaseFiles ) )
		additionalPurchaseFiles.resize( static_cast<size_t>( purchaseFilesAtMissionStart ) );
	setMissionComplete( false );	// clears the note
	return true;
}
