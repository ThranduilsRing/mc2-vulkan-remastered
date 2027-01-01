#define LOGISTICSMISSIONINFO_CPP
/*************************************************************************************************\
LogisticsMissionInfo.cpp			: Implementation of the LogisticsMissionInfo component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include "logisticsmissioninfo_internal.h"
#include "logistics_save_version.h"
#include "mc2fmt.h"
#include "mc2str.h"
#include "objective_text.h"
#include "purchase_catalog.h"
#include "rules_switch.h"
#include "../GameOS/gameos/utils/mc2log.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <optional>
#include <string_view>




LogisticsMissionInfo::LogisticsMissionInfo()
{
	currentMission = -1;
	currentStage = 0;
	groups = nullptr;
	currentMissionName = mc2::str::from_c( missionName );
	groupCount = 0;
	CBills = 0;
	if ( currentMissionName.size() < 2 )
		currentMissionName = "m0101";

	bMultiplayer = 0;
//	maxTeams = maxPlayers = 2;
}

LogisticsMissionInfo::~LogisticsMissionInfo()
{
	clear();
}

LogisticsMissionInfo::MissionInfo* LogisticsMissionInfo::MissionGroup::mission( long index ) const
{
	if ( MissionInfo* found = at( index ) )
		return found;
	if ( !outOfRangeLogged )
	{
		outOfRangeLogged = true;
		MC2_LOG(Io, Warn, "campaign: mission index {} is not one of the {} missions of the group, an empty record is used", index, std::ssize( infos ));
	}
	outOfRange = MissionInfo();
	return &outOfRange;
}

void LogisticsMissionInfo::clear()
{
	if ( groups )
	{
		groups.reset();
	}

	for (auto & additionalPurchaseFile : additionalPurchaseFiles)
	{
		additionalPurchaseFile.reset();
	}

	additionalPurchaseFiles.clear();
	lastMissionName.clear();
	linearRules = {};



	currentMission = -1;
	currentStage = 0;
	groups = nullptr;
	currentMissionName = mc2::str::from_c( missionName );
	groupCount = 0;
	CBills = 0;
	creditedAllowance = 0;
	missionPage = 0;
	dropWeight = {};
	rules = mc2::rules::GameRules{};
	rulesHaveAi = false;
	finishedAtLoad = false;
	weaponSupply = {};
	skippedMissions.clear();
	purchaseFilesAtMissionStart = -1;
	missionAddedFor.clear();
	soloStart = false;

}


std::expected<void, long> LogisticsMissionInfo::init( FitIniFile& file )
{

	clear();

	bMultiplayer = 0;
	campaignName = mc2::str::from_c( file.getFilename() );
	linearRules = {};
	if ( NO_ERR == file.seekBlock( "Linear" ) )
	{
		Linear& l = linearRules;
		file.readIdBoolean( "VehiclesOnce", l.vehiclesOnce );
		file.readIdLong( "BonusPer5Tons", l.bonusPer5Tons );
		file.readIdBoolean( "KeepLastUnit", l.keepLastUnit );
		file.readIdBoolean( "ArchiveWhenFinished", l.archiveWhenFinished );
		file.readIdBoolean( "SaveExtra", l.saveExtra );
		if ( l.saveExtra )
		{
			file.readIdBoolean( "Damage", l.damage );
			file.readIdBoolean( "Wounds", l.wounds );
			file.readIdBoolean( "Stock", l.stock );
			file.readIdBoolean( "PartStore", l.partStore );
			if ( l.stock && !l.partStore ) file.readIdBoolean( "PackageLab", l.packageLab );
			char parts[1024] = "";
			if ( l.partStore && NO_ERR == file.readIdString( "StartParts", parts, sizeof( parts ) - 1 ) ) l.startParts = parts;
			file.readIdLong( "HealRested", l.healRested );
			file.readIdLong( "HealUsed", l.healUsed );
			file.readIdLong( "RepairArmor", l.repair.armor );
			file.readIdLong( "RepairStructure", l.repair.structure );
			file.readIdLong( "RepairEngine", l.repair.engine );
		}
		for ( long* n : { &l.bonusPer5Tons, &l.healRested, &l.healUsed, &l.repair.armor, &l.repair.structure, &l.repair.engine } ) *n = std::clamp( *n, 0L, 100'000L );
	}
	// read the number of mission groups
	file.seekBlock("Campaign" );

	char resultName[256];
	resultName[0] = 0;
	long lName = 0;

	long result = file.readIdLong( "NameID", lName );
	// The imported MW4 contracts file inherits the stock Carver V NameID; its own CampaignName is the title.
	std::optional<std::string> explicitName;
	if ( result == NO_ERR && lName == 60021 )
	{
		const std::string_view path = campaignName;
		const std::string_view tail = "mw4_contracts.fit";
		if ( path.size() >= tail.size() && mc2::str::iequals( path.substr( path.size() - tail.size() ), tail ) )
		{
			explicitName = objective_text::readPlain( file, "CampaignName" );
			if ( explicitName && explicitName->empty() ) explicitName.reset();
		}
	}
	if ( explicitName )
		campaignDisplayName = *explicitName;
	else if ( result == NO_ERR )
	{
		cLoadString( lName, resultName, 255 );
		campaignDisplayName = resultName;
	}
	else
	{
		const std::optional<std::string> displayName = objective_text::readPlain( file, "CampaignName" );
		if ( !displayName )
		{
			MC2_LOG(Io, Error, "campaign: {} has no CampaignName (broken or truncated file)", campaignName);
			return std::unexpected(-1L);
		}
		campaignDisplayName = *displayName;
	}


	result = file.readIdLong( "GroupCount", groupCount );
	if ( result != NO_ERR || groupCount < 1 || groupCount > mc2::logistics_save::kMaxSavedCount )
	{
		MC2_LOG(Io, Error, "campaign: {} has no usable GroupCount ({}), no mission group to play", campaignName, groupCount);
		groupCount = 0;
		return std::unexpected(-1L);
	}

	result = file.readIdLong( "CBills", CBills );
	creditedAllowance = 0;
	dropWeight = {};

	finalVideoName = objective_text::readPlain( file, "FinalVideo" ).value_or( std::string() );


	// create storage for 'em
	groups = std::make_unique_for_overwrite<MissionGroup[]>(groupCount);

	currentStage = 0;

	char blockName[32];

	for ( int i = 0; i < groupCount; i++ )
	{
		groups[i].numberToBeCompleted = -1; // initialize

		mc2::fmt::to_buf(blockName, "Group{:d}", mc2::fmt::as_i32(i));
		if ( NO_ERR != file.seekBlock( blockName ) )
		{
			MC2_LOG(Io, Error, "campaign: {} has no block {}", campaignName, blockName);
			return std::unexpected(-1L);
		}

		file.readIdLong( "NumberToComplete", groups[i].numberToBeCompleted );
		file.readIdLong( "Tune", groups[i].logisticsTuneId);

		//Perfectly valid to have no ABL brain for this group!
		groups[i].ablBrainName = objective_text::readPlain( file, "ABLScript" ).value_or( "NONE" );

		const std::optional<std::string> video = objective_text::readPlain( file, "Video" );
		if ( !video )
		{
			MC2_LOG(Io, Warn, "campaign: {} group {} has no Video", campaignName, i);
		}
		groups[i].videoFileName = video.value_or( std::string() );
		groups[i].videoShown = 0;

		// A group without a PreVideo key has no pre-video: the name stays empty.
		if ( const std::optional<std::string> preVideo = objective_text::readPlain( file, "PreVideo" ) )
		{
			groups[i].bigVideoName = *preVideo;
			groups[i].bigVideoShown = 0;
		}

		const std::optional<std::string> operationFile = objective_text::readPlain( file, "OperationFile" );
		groups[i].operationFileName = ( operationFile && !operationFile->empty() ) ? *operationFile : std::string( "mcl_cm_opplayer.fit" );

		long missionCount = 0;
		// read the number of missions in the group
		file.readIdLong( "MissionCount", missionCount );
		if ( mc2::logistics_save::clampSavedCount( missionCount ).outOfRange )
		{
			MC2_LOG(Io, Error, "campaign: {} {} MissionCount {} is outside 0..{}", campaignName, blockName, missionCount, mc2::logistics_save::kMaxSavedCount);
			groupCount = 0;
			return std::unexpected(-1L);
		}

		for ( int j = 0; j < missionCount; j++ )
		{
			std::unique_ptr<MissionInfo> info = std::make_unique<MissionInfo>();

			mc2::fmt::to_buf(blockName, "Group{:d}Mission{:d}", mc2::fmt::as_i32(i), mc2::fmt::as_i32(j));
			if ( NO_ERR == file.seekBlock( blockName ) )
			{
				const std::optional<std::string> fileName = objective_text::readPlain( file, "FileName", 1023 );
				if ( !fileName )
				{
					MC2_LOG(Io, Error, "campaign: {} block {} has no FileName", campaignName, blockName);
					return std::unexpected(-1L);
				}

				MissionInfo* pInfo = info.get();
				groups[i].infos.push_back( std::move(info) );

				const std::string path = std::string( missionPath ) + *fileName + ".fit";

				pInfo->fileName = *fileName;

				pInfo->completed = 0;


				FitIniFile missionFile;

				if ( NO_ERR != missionFile.open( path.c_str() ) )
				{
					MC2_LOG(Io, Error, "campaign: {} lists mission file {} which cannot be opened", campaignName, path);
					return std::unexpected(-1L);
				}
				// Without its terrain .pak the mission builds a map of side 0 and crashes at load: refuse it here, by name.
				const std::string pakPath = std::string( missionPath ) + *fileName + ".pak";
				if ( PacketFile pak; NO_ERR != pak.open( pakPath.c_str() ) )
				{
					MC2_LOG(Io, Error, "campaign: {} lists mission {} whose terrain file {} is missing or unreadable", campaignName, *fileName, pakPath);
					return std::unexpected(-1L);
				}

				readMissionInfo( missionFile, pInfo );

				pInfo->videoName = objective_text::readPlain( file, "VideoOverride", 254 ).value_or( std::string() );

				file.readIdBoolean( "Mandatory", pInfo->mandatory );

				file.readIdBoolean( "CompletePrevious", pInfo->completePrevious );

				std::string purchaseFile = objective_text::readPlain( file, "PurchaseFile", 1023 ).value_or( std::string() );
				pInfo->purchaseFileNamed = !purchaseFile.empty();
				if ( purchaseFile.empty() )
				{
					purchaseFile = "purchase_All";
				}

				file.readIdBoolean( "Hidden", pInfo->hidden );
				file.readIdLong( "Places", pInfo->places );

				if ( NO_ERR != file.readIdBoolean( "PlayLogistics", pInfo->playLogistics ) )
					pInfo->playLogistics = true;


				if ( NO_ERR != file.readIdBoolean( "PlaySalvage", pInfo->playSalvage ) )
					pInfo->playSalvage = true;


				if ( NO_ERR != file.readIdBoolean( "PlayPilotPromotion", pInfo->playPilotPromotion ) )
					pInfo->playPilotPromotion = true;


				if ( NO_ERR != file.readIdBoolean( "PlayPurchasing", pInfo->playPurchasing ) )
					pInfo->playPurchasing = true;

				if ( NO_ERR != file.readIdBoolean( "PlaySelection", pInfo->playMissionSelection ) )
				{
					pInfo->playMissionSelection = false;
				}

				pInfo->purchaseFileName = std::string( missionPath ) + purchaseFile + ".fit";
			}
		}

	}

	return {};
}

static constexpr unsigned long kMaxBlurb = 4095;	// characters of a mission's briefing text

bool LogisticsMissionInfo::missionReadable( const std::string& missionFileName )
{
	const std::string path = std::string( missionPath ) + missionFileName + ".fit";
	FitIniFile file;
	if ( missionFileName.empty() || NO_ERR != file.open( path.c_str() ) || NO_ERR != file.seekBlock( "MissionSettings" ) )
		return false;
	if ( PacketFile pak; NO_ERR != pak.open( ( std::string( missionPath ) + missionFileName + ".pak" ).c_str() ) )
		return false;
	bool useResource = false;
	if ( NO_ERR == file.readIdBoolean( "MissionNameUseResourceString", useResource ) && useResource )
	{
		unsigned long id = 0;
		if ( NO_ERR != file.readIdULong( "MissionNameResourceStringID", id ) )
			return false;
	}
	else if ( !objective_text::readPlain( file, "MissionName" ) )
		return false;
	return objective_text::readPlain( file, "Blurb2", kMaxBlurb ).has_value();
}

void LogisticsMissionInfo::readMissionInfo( FitIniFile& file, LogisticsMissionInfo::MissionInfo* pInfo )
{

	long result = file.seekBlock( "MissionSettings" );
	Assert( result == NO_ERR, 0, "Coudln't find the mission settings block in the mission file" );

	bool bRes = 0;

	result = file.readIdBoolean( "MissionNameUseResourceString", bRes );
	//Assert( result == NO_ERR, 0, "couldn't find the MissionNameUseResourceString" );
	if ( bRes )
	{
		char resourceName[256];
		unsigned long lRes = 0;
		result = file.readIdULong( "MissionNameResourceStringID", lRes );
		Assert( result == NO_ERR, 0, "couldn't find the MissionNameResourceStringID" );
		cLoadString( lRes, resourceName, 255 );
		pInfo->missionDescriptiveName = resourceName;
	}
	else
	{
		const std::optional<std::string> friendlyName = objective_text::readPlain( file, "MissionName" );
		Assert( friendlyName.has_value(), 0, "couldn't find the missionName" );
		pInfo->missionDescriptiveName = friendlyName.value_or( std::string() );
	}

	const std::optional<std::string> blurb = objective_text::readPlain( file, "Blurb2", kMaxBlurb );
	Assert( blurb.has_value(), 0, "couldn't find the mission blurb" );
	pInfo->description = blurb.value_or( std::string() );

	bool tmpBool = false;
	result = file.readIdBoolean("Blurb2UseResourceString", tmpBool);
	if (NO_ERR == result && tmpBool )
	{
		unsigned long tmpInt = 0;
		result = file.readIdULong("Blurb2ResourceStringID", tmpInt);
		if (NO_ERR == result)
		{
			char resourceBlurb[2048];
			cLoadString( tmpInt, resourceBlurb, 2047 );
			pInfo->description = resourceBlurb;
		}
	}

	result = file.readIdLong( "ResourcePoints", pInfo->resourcePoints );
	result = file.readIdLong("AdditionalCBills", pInfo->additionalCBills );
	float fTmp;
	result = file.readIdFloat( "DropWeightLimit", fTmp );
	if ( result != NO_ERR )
		pInfo->dropWeight = 300;
	else
		pInfo->dropWeight = fTmp;


	if ( NO_ERR != file.readIdBoolean( "AirStrikesEnabledDefault", pInfo->enableAirStrike) )
		pInfo->enableAirStrike = 1;

	if ( NO_ERR != file.readIdBoolean( "MineLayersEnabledDefault", pInfo->enableMineLayer) )
		pInfo->enableMineLayer = 1;

	if ( NO_ERR != file.readIdBoolean("ScoutCoptersEnabledDefault", pInfo->enableScoutCopter) )
		pInfo->enableScoutCopter = 1;

	if ( NO_ERR != file.readIdBoolean("SalvageCraftEnabledDefault", pInfo->enableSalavageCraft) )
		pInfo->enableSalavageCraft = 1;


	if ( NO_ERR != file.readIdBoolean( "SensorProbesEnabledDefault", pInfo->enableSensorStrike) )
		pInfo->enableSensorStrike = true;

	if ( NO_ERR != file.readIdBoolean( "RepairVehicleEnabledDefault", pInfo->enableRepairTruck ) )
		pInfo->enableRepairTruck = true;

	if ( NO_ERR != file.readIdBoolean("ArtilleryPieceEnabledDefault", pInfo->enableArtilleryPiece) )
		pInfo->enableArtilleryPiece = 0;
}

int LogisticsMissionInfo::getPlaces() const
{
	// a file name shared by missions of two stages: the stage being played answers first, even when it names no places
	if ( groups && currentStage >= 0 && currentStage < groupCount )
		for ( const auto& info : groups[currentStage].infos )
			if ( mc2::str::iequals( info->fileName, currentMissionName ) )
				return info->places > 0 ? static_cast<int>( std::min( info->places, 12L ) ) : 12;
	for ( int g = 0; g < groupCount; ++g )
		for ( const auto& info : groups[g].infos )
			if ( info->places > 0 && mc2::str::iequals( info->fileName, currentMissionName ) ) return static_cast<int>( std::min( info->places, 12L ) );
	return 12;
}

std::expected<void, long> LogisticsMissionInfo::load( FitIniFile& file, const mc2::career::HomeSlot& home )
{
	finishedAtLoad = false;	// a save that names no campaign must not inherit the last load's mark
	skippedMissions.clear();	// nor the last load's skipped missions (the skirmish path below returns before init() clears)
	purchaseFilesAtMissionStart = -1;
	missionAddedFor.clear();
	// read the campaign file name
	long result = file.seekBlock( "General" );
	if ( result != NO_ERR )
	{
		MC2_LOG(Io, Error, "campaign save: no General block, the save is not loaded");
		return std::unexpected(-1L);
	}

	char campaignFileName[objective_text::kMaxTextLength + 1] = {};
	result = file.readIdString( "CampaignFile", campaignFileName, sizeof(campaignFileName) );
	if ( result != NO_ERR && result != VARIABLE_NOT_FOUND )
		return std::unexpected(CAMPAIGN_FILE_UNAVAILABLE);
	if ( !campaignFileName[0] )
	{
		// A skirmish save (or an old one) names no campaign: nothing to restore here, the rest of the logistics data loads as before.
		MC2_LOG(Io, Warn, "campaign save: the General block names no CampaignFile, the campaign is left as it is");
		rulesHaveAi = mc2::rules::fitHasAi( file ); rules = mc2::rules::readFit( file, mc2::rules::legacyCampaignMods );	// a skirmish save still carries its rules
		weaponSupply.load(file);
		return {};
	}

	FitIniFile campaignFile;
	if ( NO_ERR != campaignFile.open( campaignFileName ) )
	{
		MC2_LOG(Io, Error, "campaign save: the campaign file {} of this save cannot be opened, the save is not loaded", campaignFileName);
		return std::unexpected(CAMPAIGN_FILE_UNAVAILABLE);
	}

	campaignName = campaignFileName;

	// initialize this with campaign info
	if ( !init( campaignFile ) )
	{
		MC2_LOG(Io, Error, "campaign save: the campaign file {} of this save is broken, the save is not loaded", campaignFileName);
		return std::unexpected(CAMPAIGN_FILE_UNAVAILABLE);
	}
	currentMission = 0;

	// Before the ledger below: bought drop weight is kept only when its mission is the current one, and refunded otherwise.
	if ( !home.mission.empty() && !setContractMission( home.mission ) )
		MC2_LOG(Io, Warn, "[CAREER v1] event=contract_map_missing mission={}: the company loads without it", home.mission);

	// reset rp
	file.readIdLong( "CBills", CBills );
	creditedAllowance = 0;
	// A save from before this key and written after an advance cannot be told apart from one that holds the allowance: it loads as it always did.
	// Written only when the current mission was named by advancing, without its allowance in the balance; an older save has none and holds it.
	bool allowancePending = false;
	file.readIdBoolean( "AllowancePending", allowancePending );

	// bought drop weight (absent = none). It is held aside until the current mission is chosen below: it applies to that mission or is refunded.
	long dwPurchases = 0;
	long dwSpent = 0;
	file.readIdLong( "DropWeightPurchases", dwPurchases );
	file.readIdLong( "DropWeightSpent", dwSpent );
	dropweight::Ledger savedDropWeight;
	savedDropWeight.count = static_cast<int>( std::clamp( dwPurchases, 0L, 1000L ) );
	savedDropWeight.mission = objective_text::readPlain( file, "DropWeightMission" ).value_or( std::string() );
	// a save from before 11-29 names no mission: its campaign-long purchases are refunded at the price they were bought for
	savedDropWeight.spent = savedDropWeight.mission.empty() ? dropweight::legacyPriceSum( savedDropWeight.count )
	                                                        : std::clamp( dwSpent, 0L, dropweight::priceSum( savedDropWeight.count ) );
	dropWeight = {};

	// set the current mission group
	file.readIdLong( "Group", currentStage );

	// A campaign with its own save block can be rebuilt with other groups: the save's group number and its lists of won missions would then
	// name the wrong ones, or a stage past the last would count as a finished campaign. The picked mission of the save must be one of its
	// group's missions; a finished campaign names none.
	if ( linearRules.saveExtra && !isHomeCampaign() )
	{
		const std::string picked = objective_text::readPlain( file, "MissionFileName", 1023 ).value_or( std::string() );
		// A final MC1 save is an archive. Refuse continuation during the non-mutating
		// probe, before clamping the stage could reopen and repay the last mission.
		if ( linearRules.partStore && currentStage >= groupCount && picked.empty() )
			return std::unexpected( CAMPAIGN_SAVE_FINISHED );
		// The six-contract campaign kept its filename. Two prerequisites were
		// inserted before its last three selections. Its former end is now open.
		if ( finalVideoName == "mw4_thark03" && groupCount > 8 &&
			 objective_text::readPlain( file, "ActiveMod" ).value_or( "" ) == "mw4_campaign" )
		{
			if ( currentStage == 6 && picked.empty() ) currentStage = 8;
			else if ( currentStage == 3 && mc2::str::iequals( picked, "mw4_talon01" ) ) currentStage = 4;
			else if ( currentStage == 4 && mc2::str::iequals( picked, "mw4_hesp02" ) ) currentStage = 5;
			else if ( currentStage == 5 && mc2::str::iequals( picked, "mw4_exford03" ) ) currentStage = 7;
		}
		const bool inGroup = currentStage >= 0 && currentStage < groupCount &&
			std::ranges::any_of( groups[currentStage].infos, [&]( const auto& info ) { return mc2::str::iequals( info->fileName, picked ); } );
		if ( !picked.empty() && !inGroup )
		{
			MC2_LOG(Io, Warn, "campaign save: group {} does not hold its mission {} in this campaign file; the save is from an older layout of the campaign and is not loaded", currentStage, picked);
			return std::unexpected( CAMPAIGN_SAVE_OTHER_LAYOUT );
		}
	}

	finishedAtLoad = currentStage >= groupCount;
	currentStage = std::clamp( currentStage, 0L, groupCount - 1 );

	// set completed missions
	long count;
	file.readIdLong( "CompletedMissions", count );

	char header[32];

	// The missions skipped after a loss (item 1196): only a save that has any lists them, so every other save has neither key.
	long skippedCount = 0;
	if ( NO_ERR == file.readIdLong( "SkippedMissions", skippedCount ) )
		for ( long i = 0; i < mc2::logistics_save::clampSavedCount( skippedCount ).value; i++ )
		{
			mc2::fmt::to_buf(header, "Skipped{:d}", mc2::fmt::as_i32(i));
			const std::optional<std::string> skipped = objective_text::readPlain( file, header, 1023 );
			if ( !skipped || skipped->empty() )
				break;	// the writer leaves no hole: the list ends at its first missing entry
			skippedMissions.push_back( *skipped );
		}

	MissionGroup* pGroup = &groups[currentStage];

	file.readIdBoolean( "BigMoviePlayed", pGroup->bigVideoShown);

	long numberCompleted = 0;

	// A stage's save lists each completed mission once, so it never holds more entries than the stage has missions.
	if ( count < 0 || count > std::ssize( pGroup->infos ) )
	{
		MC2_LOG(Io, Warn, "campaign save: CompletedMissions {} is outside 0..{} for stage {}, only the stage's entries are read", count, std::ssize( pGroup->infos ), currentStage);
		count = std::clamp( count, 0L, static_cast<long>( std::ssize( pGroup->infos ) ) );
	}

	for ( int i = 0; i < count; i++ )
	{
		long cnt = 0;
		mc2::fmt::to_buf(header, "Mission{:d}", mc2::fmt::as_i32(i));
		if ( NO_ERR != file.readIdLong( header, cnt ) )
		{
			MC2_LOG(Io, Warn, "campaign save: {} is missing, skipped", header);
			continue;
		}

		MissionInfo* pInfo = pGroup->at( cnt );
		if ( !pInfo )
		{
			// A save from another campaign, or a hand-edited one: the index names no mission of this group.
			MC2_LOG(Io, Warn, "campaign save: completed mission index {} is not one of the {} missions of stage {}, skipped", cnt, std::ssize( pGroup->infos ), currentStage);
			continue;
		}
		if ( pInfo->completed )
			continue;	// listed twice: one completion
		if ( cnt == 0 && isHomeCampaign() && !home.won )
			continue;	// the slot was won with another map than the contract's

		pInfo->completed = 1;
		numberCompleted ++;

	}

	if ( numberCompleted >= pGroup->numberToBeCompleted  ) // unhide necessary missions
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
	}



	// The mission the player had picked is saved by name: select it again while it is still open in this stage. An older or edited save
	// falls back to the mission at the completed count, else to the first open mission.
	const std::string savedMission = objective_text::readPlain( file, "MissionFileName", 1023 ).value_or( std::string() );
	const auto isOpen = []( const MissionInfo* p ) { return p && !p->completed && !p->hidden; };
	const MissionInfo* pNext = nullptr;
	for ( const auto& info : pGroup->infos )
		if ( !pNext && !savedMission.empty() && isOpen( info.get() ) && mc2::str::iequals( info->fileName, savedMission ) )
			pNext = info.get();
	if ( !pNext && pGroup->at( count ) && !pGroup->at( count )->completed )
		pNext = pGroup->at( count );
	for ( const auto& info : pGroup->infos )
		if ( !pNext && isOpen( info.get() ) )
			pNext = info.get();
	// The mission the drop weight was bought for is the one the player had picked: select it again while it is still open in this stage.
	// A pick the save names outright wins; a drop weight naming another mission is then refunded below.
	const bool pickedByName = pNext && !savedMission.empty() && mc2::str::iequals( pNext->fileName, savedMission );
	for ( const auto& info : pGroup->infos )
		if ( !pickedByName && !savedDropWeight.mission.empty() && isOpen( info.get() ) &&
			 mc2::str::iequals( mc2::str::erase_first( info->fileName, ".fit" ), savedDropWeight.mission ) )
			pNext = info.get();
	if ( pNext )
	{
		// The saved balance already holds the picked mission's AdditionalCBills: re-selecting restores the selection, not a second payment.
		const long savedCBills = CBills;
		auto selected = setNextMission( pNext->fileName.c_str() );
		const MissionInfo* chosen = pNext;
		if ( !selected )
		{
			MC2_LOG(Io, Warn, "campaign save: mission {} of stage {} could not be selected (error {}); another open mission is used", pNext->fileName, currentStage, selected.error());
			for ( const auto& info : pGroup->infos )
			{
				if ( info.get() == pNext || !isOpen( info.get() ) )
					continue;
				selected = setNextMission( info->fileName.c_str() );
				if ( selected )
				{
					chosen = info.get();
					break;
				}
			}
		}
		if ( !selected )
		{
			currentMission = -1;
			currentMissionName.clear();
			chosen = nullptr;
			MC2_LOG(Io, Error, "campaign save: no open mission of stage {} could be selected", currentStage);
		}
		// The saved balance holds pNext's payment: swap it for the payment of the mission now current.
		if ( chosen == pNext && allowancePending )
		{
			CBills = savedCBills;
			creditedAllowance = 0;
		}
		else
		{
			CBills = savedCBills - ( allowancePending ? 0 : pNext->additionalCBills ) + ( chosen ? chosen->additionalCBills : 0 );
			creditedAllowance = chosen ? chosen->additionalCBills : 0;
		}
	}

	if ( !savedDropWeight.mission.empty() && savedDropWeight.mission == currentMissionName )
		dropWeight = std::move( savedDropWeight );
	else
		CBills += savedDropWeight.spent;	// bought for a mission that is gone (completed, or another stage): refunded


	playerName = objective_text::readPlain( file, "PlayerName", MAX_PLAYER_NAME_LENGTH - 1 ).value_or( std::string() );

	// The mission's bonus-file boundary (absent in older saves): kept only when it names this mission and fits the saved list, below.
	long savedBoundary = -1;
	std::string savedBoundaryFor;
	file.readIdLong( "PurchaseFilesAtMissionStart", savedBoundary );
	savedBoundaryFor = objective_text::readPlain( file, "PurchaseFilesFor" ).value_or( std::string() );
	// A save with a Playthrough was written by a game that repaired the list when it loaded it: the list is complete as it stands.
	const bool listIsComplete = !objective_text::readPlain( file, "Playthrough" ).value_or( std::string() ).empty();

	if ( NO_ERR == file.seekBlock( "AdditionalPurchaseFiles" ) )
	{
		int i = 0;
		while( true )
		{
			mc2::fmt::to_buf(header, "File{:d}", mc2::fmt::as_i32(i));
			char tmp[256];

			if ( NO_ERR == file.readIdString( header, tmp, 255 ) )
			{
				auto pfName = std::make_unique_for_overwrite<char[]>(strlen( tmp )+1);
				strcpy( pfName.get(), tmp );
				additionalPurchaseFiles.push_back( std::move(pfName) );
				i++;
			}
			else
				break;
		}


	}

	// Bonus tech of the stock missions this save has already passed: an older save, or one that jumped stages, may not hold it.
	// A mission skipped after a loss (item 1196) passed nothing: its bonus file is not handed out.
	// A rules-switch scratch save was just written from the live campaign: it holds exactly the awards earned, so nothing is reconstructed.
	// A save with a Playthrough key (since 12-30) already had its list repaired at the load before: a missed technology objective stays missed.
	if ( !mc2::rules_switch::tolerantLoad() )
	{
		const auto skipped = [this]( std::string_view fileName ) {
			const std::string name = mc2::str::erase_first( fileName, ".fit" );
			return std::ranges::any_of( skippedMissions, [&]( const auto& s ) { return mc2::str::iequals( s, name ); } );
		};
		std::vector<std::string> passed, held;
		for ( long g = 0; g < groupCount; g++ )
			for ( const auto& info : groups[g].infos )
				if ( ( g < currentStage || ( g == currentStage && info->completed ) ) && !skipped( info->fileName ) )
					passed.push_back( info->fileName );
		for ( const auto& f : additionalPurchaseFiles )
			held.emplace_back( f.get() );
		const bool keepBoundary = savedBoundary >= 0 && savedBoundary <= std::ssize( additionalPurchaseFiles ) &&
			!savedBoundaryFor.empty() && mc2::str::iequals( savedBoundaryFor, currentMissionName );
		// A passed mission's file joins the part held before this mission, so a skip keeps it.
		const std::vector<std::string> missing = listIsComplete ? std::vector<std::string>()
			: mc2purchase::missingBonusFiles( passed, held, missionPath, []( const std::string& p ) { return fileExists( p.c_str() ) != 0; } );
		for ( const auto& path : missing )
		{
			auto pfName = std::make_unique_for_overwrite<char[]>( path.size() + 1 );
			strcpy( pfName.get(), path.c_str() );
			if ( keepBoundary )
				additionalPurchaseFiles.insert( additionalPurchaseFiles.begin() + savedBoundary++, std::move( pfName ) );
			else
				additionalPurchaseFiles.push_back( std::move( pfName ) );
		}
		if ( keepBoundary )
		{
			purchaseFilesAtMissionStart = savedBoundary;
			missionAddedFor = currentMissionName;
		}
	}

	rulesHaveAi = mc2::rules::fitHasAi( file ); rules = mc2::rules::readFit( file, mc2::rules::legacyCampaignMods );	// optional block: an older save has none and plays under today's rules
	weaponSupply.load(file);
	return {};

}
void LogisticsMissionInfo::save( FitIniFile& file, const std::optional<mc2::career::SaveLabel>& homeLabel )
{
	// save the campaign file name
	file.writeIdString( "CampaignFile", campaignName.c_str() );
	file.writeIdString( "CampaignName", campaignDisplayName.c_str() );

	// save the player name
	file.writeIdString( "PlayerName", playerName.c_str() );

	// save the rp
	file.writeIdLong( "CBills", CBills );
	if ( dropWeight.count > 0 )
	{
		file.writeIdLong( "DropWeightPurchases", dropWeight.count );
		file.writeIdLong( "DropWeightSpent", dropWeight.spent );
		file.writeIdString( "DropWeightMission", dropWeight.mission.c_str() );
	}

	// save the current mission group
	file.writeIdLong( "Group", currentStage );
	int count = 0;
	char header[32];

	if ( currentStage < groupCount )
	{

		// save the missions completed thus far in the mission group
		MissionGroup* pGroup = &groups[currentStage];

		file.writeIdBoolean( "BigMoviePlayed", pGroup->bigVideoShown);
		if ( !bMultiplayer && currentMission >= 0 && !creditedAllowance && pGroup->mission(currentMission)->additionalCBills )
			file.writeIdBoolean( "AllowancePending", true );

		// write out the name of the mission, for ease of filling dialog
		if ( homeLabel )
		{
			file.writeIdString( "MissionName", homeLabel->title.c_str() );
			if ( !homeLabel->mission.empty() )
				file.writeIdString( "MissionFileName", homeLabel->mission.c_str() );
		}
		else
		{
			MissionInfo* pInfo = pGroup->mission(currentMission);
			file.writeIdString( "MissionName", pInfo->missionDescriptiveName.c_str() );
			file.writeIdString( "MissionFileName", pInfo->fileName.c_str() );
		}

		int curMission = 0;
		for ( auto iter = pGroup->infos.begin(); iter != pGroup->infos.end(); ++iter, curMission++ )
		{
			if ( (*iter)->completed )
			{
				mc2::fmt::to_buf(header, "Mission{:d}", mc2::fmt::as_i32(count));
				file.writeIdLong( header, curMission );
				count++;
			}
		}
	}

	file.writeIdLong( "CompletedMissions", count );

	// Where the running mission's own bonus files start in the list below, so a skip after a quickload drops only those.
	if ( purchaseFilesAtMissionStart >= 0 && !missionAddedFor.empty() )
	{
		file.writeIdLong( "PurchaseFilesAtMissionStart", purchaseFilesAtMissionStart );
		file.writeIdString( "PurchaseFilesFor", missionAddedFor.c_str() );
	}

	// The missions skipped after a loss (item 1196). Only a save that has any lists them: every other save keeps its bytes.
	if ( !skippedMissions.empty() )
	{
		file.writeIdLong( "SkippedMissions", static_cast<long>( std::ssize( skippedMissions ) ) );
		for ( long i = 0; i < std::ssize( skippedMissions ); i++ )
		{
			mc2::fmt::to_buf(header, "Skipped{:d}", mc2::fmt::as_i32(i));
			file.writeIdString( header, skippedMissions[static_cast<size_t>( i )].c_str() );
		}
	}


	file.writeBlock( "AdditionalPurchaseFiles" );
	int i = 0;
	for (auto & additionalPurchaseFile : additionalPurchaseFiles)
	{
		mc2::fmt::to_buf(header, "File{:d}", mc2::fmt::as_i32(i));

		file.writeIdString( header, additionalPurchaseFile.get() );
		i++;
	}

	// The running mission's AI library is what this save's ABL environment was compiled with; the load must recompile the same one.
	auto savedRules = rules;
	if ( mc2::rules::g_published && mc2::rules::g_savingMission ) savedRules.ai = mc2::rules::current().ai;	// a save between missions keeps the AI chosen in the bay
	if ( mc2::rules::g_savingMission ) savedRules.pilotOnly = mc2::rules::current().pilotOnly;	// Pilot only as the running mission has it (a mod may set it); a save between missions keeps the campaign's own value
	mc2::rules::writeFit( file, savedRules, mc2::rules::g_published );	// optional [GameRules] block, only when a rule differs from the defaults (no save version bump)
	weaponSupply.save(file);
}
