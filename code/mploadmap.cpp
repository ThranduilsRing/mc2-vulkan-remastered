#include "mp_ui_guards.h"
#include "Platform/FileSystem.hpp"
#include <algorithm>
#include "mc2str.h"
#define MPLOADMAP_CPP
/*************************************************************************************************\
MPLoadMap.cpp			: Implementation of the MPLoadMap component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"mploadmap.h"
#include"UiDefs.h"
#include"prefs.h"
#include"inifile.h"
#include "../res/strings.res.h"
#include"missionbriefingscreen.h"
#include "mc2fmt.h"
#include "loading_detail.h"
#include "vfs.h"
#include "save_select.h"
#include "logistics_save_version.h"
#include <set>
#include <vector>
#include "campaign_preview.h"
#include "resource_messages.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "mc2x_catalogue.h"
#include "Platform/Process.hpp"
#include <memory>

#ifndef GAMESOUND_H
#include"gamesound.h"
#endif

constexpr auto CHECK_BUTTON = 200;

static int connectionType = 0;

static const int FIRST_BUTTON_ID = 1000010;
static const int OK_BUTTON_ID = 1000001;
static const int CANCEL_BUTTON_ID = 1000002;
static const int RULES_BUTTON_ID = 7701;	// legacyId of game.mcl_mp_loadmap.button.rules (defs-only button)
static const char* const kMpRulesButtonKey = "game.mcl_mp_loadmap.button.rules";

// Keys for the v2 mcl_mp_loadmap.fit page text elements (map info panel).
static const char* const kMpMaxPlayersKey  = "game.mcl_mp_loadmap.text.maximum_players";
static const char* const kMpMapNameKey     = "game.mcl_mp_loadmap.text.map_name_header";
static const char* const kMpMissionTypeKey = "game.mcl_mp_loadmap.text.mission_type";
static const char* const kMpMapInfoKey      = "game.mcl_mp_loadmap.text.map_info";
static const char* const kMpMainHeaderKey   = "game.mcl_mp_loadmap.text.main_header";
static const char* const kMpOverviewKey     = "game.mcl_mp_loadmap.rect.overview";
static const char* const kMpInfoOutlineKey  = "game.mcl_mp_loadmap.rect.outline_rect_for_map_info_text";
static const char* const kMpMapKey          = "game.mcl_mp_loadmap.image.this_static_is_for_the_tac_map";
static constexpr auto kMapGroupKey = "game.mcl_mp_loadmap_list0.combo.campaign_pack";

// "MAP NAME : x" in the stock table: the label's colon follows the word directly.
static std::string tightColon( std::string label )
{
	if ( const auto at = label.find( " : " ); at != std::string::npos )
		label.erase( at, 1 );
	return label;
}

static void setMapNameToFileName( mc2::czstring pFileName, std::span<char> missionName )
{
	mc2::fmt::to_buf_n( missionName.data(), missionName.size(), "{}", mc2::fmt::safe(static_cast<const char*>(pFileName)) );
}

static void readMapNameFromFile( FitIniFile& file, mc2::czstring pFileName, std::span<char> missionName )
{
	missionName[0] = 0;
	long result = file.seekBlock( "MissionSettings" );
	if ( NO_ERR != result )
	{
		setMapNameToFileName( pFileName, missionName );
		return;
	}

	bool bRes = 0;

	result = file.readIdBoolean( "MissionNameUseResourceString", bRes );
	//Assert( result == NO_ERR, 0, "couldn't find the MissionNameUseResourceString" );
	if ( bRes )
	{
		unsigned long lRes;
		result = file.readIdULong( "MissionNameResourceStringID", lRes );
		if ( NO_ERR != result )
			setMapNameToFileName( pFileName, missionName );
		else
			cLoadString( lRes, missionName.data(), static_cast<long>(missionName.size()) );
	}
	else
	{
		result = file.readIdString( "MissionName", missionName.data(), static_cast<long>(missionName.size()) );
		if ( NO_ERR != result || missionName[0] == 0 )
			setMapNameToFileName( pFileName, missionName );
	}
}

MPLoadMap::MPLoadMap()
{
	bDone = 0;

	status = RUNNING;
	helpTextArrayID = 6;
	mapListPage = nullptr;
}

MPLoadMap::~MPLoadMap()
{
	mapList.destroy();
	mapListPage.reset();
}

int MPLoadMap::indexOfButtonWithID(int id)
{
	int i;
	for (i = 0; i < buttonCount; i++)
	{
		if (buttons[i].getID() == id)
		{
			return i;
		}
	}
	return -1;
}

void MPLoadMap::init(FitIniFile* file)
{
	LogisticsScreen::init( *file, "Static", "Text", "Rect", "Button" );

	if ( buttonCount )
	{
		for ( int i = 0; i < buttonCount; i++ )
		{
			buttons[i].setMessageOnRelease();
			if (buttons[i].getID() == 0)
			{
				buttons[i].setID(FIRST_BUTTON_ID + i);
			}
		}
	}

	file->seekBlock( "EnterAnim" );
	enterAnim.init( file, "" );
	file->seekBlock( "LeaveAnim" );
	exitAnim.init( file, "" );



	{
		char path[256];
		strcpy( path, artPath );
		strcat( path, "mcl_mp_loadmap_list0.fit" );
		
		FitIniFile PNfile;
		if ( NO_ERR != PNfile.open( path ) )
		{
			char error[256];
			mc2::fmt::to_buf(error, "couldn't open file {}", mc2::fmt::safe(path));
			Assert( 0, 0, error );
			return;
		}
		PNfile.seekBlock("MapList"); /*for some reason aListBox::init(...) doesn't do the seekBlock itself*/
		mapList.init(&PNfile, "MapList");
		templateItem.init( &PNfile, "Text0" );
	
	}

	mapList.setOrange( true );

	// Mirror mapList into the new ImGui defs renderer (game.mcl_mp_loadmap_list0,
	// converted from mcl_mp_loadmap_list0.fit). See syncMapListPage().
	if ( UiDefs::gameOsUiDefsEnabled() )
	{
		const std::string replacementPath = UiDefs::replacementPathForLegacyFit( "mcl_mp_loadmap_list0.fit" );
		if ( !replacementPath.empty() )
		{
			mapListPage = std::make_unique<UiDefs::GameOSPage>();
			if ( !mapListPage->load( replacementPath.c_str() ) )
			{
				mapListPage.reset();
				mapListPage = nullptr;
			}
		}
	}
}

void MPLoadMap::begin()
{
	// fill up the dialog....
	LogisticsDialog::begin();

	bIsSingle = false;
	if ( mapListPage )
		mapListPage->setElementVisible( kMapGroupKey, false );
	setDefsElementText( kMpMainHeaderKey, "LOAD MAP" );
	setDefsElementVisible( kMpMaxPlayersKey, true );
	for ( const auto* key : {kMpOverviewKey, kMpInfoOutlineKey, kMpMapInfoKey} )
		setDefsElementShiftY( key, 0 );
	seedDialog( 0 );
	setDefsElementVisible( kMpRulesButtonKey, false );




}

void MPLoadMap::beginSingleMission()
{
	// fill up the dialog....
	LogisticsDialog::begin();

	bIsSingle = true;
	setDefsElementText( kMpMainHeaderKey, "SOLO MISSION" );
	setDefsElementVisible( kMpMaxPlayersKey, false );
	for ( const auto* key : {kMpOverviewKey, kMpInfoOutlineKey, kMpMapInfoKey} )
		setDefsElementShiftY( key, -18 );
	group = 0;
	groups = {"Stock MC2", "Loose maps"};
	packRows.clear();
	cachedLists.clear();
	if ( !packScan.valid() )
		packScan = PlayerFrontEnd::scanPackMissions();
	if ( mapListPage )
	{
		mapListPage->setElementVisible( kMapGroupKey, true );
		mapListPage->setListItems( kMapGroupKey, groups );
		mapListPage->setListSelection( kMapGroupKey, group );
	}
	seedDialog( 1 );
	setDefsElementVisible( kMpRulesButtonKey, true );
	rulesRequested = false;
}

void MPLoadMap::seedDialog( bool bSeedSingle )
{
	mapList.removeAllItems( true );

	if ( bSeedSingle && group >= 0 && group < static_cast<int>( cachedLists.size() ) && cachedLists[group].built )
	{
		for ( const auto& row : cachedLists[group].rows )
		{
			aLocalizedListItem* pEntry = new aLocalizedListItem();
			*pEntry = templateItem;
			pEntry->resize( row.width, pEntry->height() );
			pEntry->setHiddenText( row.hidden.c_str() );
			pEntry->setText( row.text.c_str() );
			pEntry->sizeToText();
			mapList.AddItem( pEntry );
		}
		setDefsElementTextureNode( kMpMapKey, 0 );
		mapList.SelectItem( 0 );
		updateMapInfo();
		return;
	}

	// Maps come from the merged VFS index (mods + loose + FST), so a mod-only or FST-only map
	// is listed. Enumerated at menu time only; sorted by key, one entry per name.
	for ( const auto& mapEntry : mc2::vfs::enumerate( missionPath, ".fit" ) )
	{
		if ( mapEntry.key.ends_with("/gaea_peaks_01.fit") || mapEntry.key.ends_with("/mc2_editor_working.fit") )
			continue;
		if ( bSeedSingle && (group > 1 || mapEntry.provider == mc2::vfs::Provider::Mod ||
		     (mapEntry.provider == mc2::vfs::Provider::Loose) != (group == 1)) )
			continue;
		char name[256];	// addFile strips ".fit" in place, so it gets a writable copy
		strncpy( name, mapEntry.name.c_str(), sizeof(name) - 1 );
		name[sizeof(name) - 1] = '\0';
		addFile( name, bSeedSingle );
	}

	if ( bSeedSingle )
	{
		// Missions of every installed mission pack, "<name> [<pack>]"; picking one plays it in this session (mainmenu.cpp).
		for ( const auto& other : packRows )
		{
			if ( other.group != groups[group] )
				continue;
			std::string pack, stem;
			const bool catalogueRow = !mc2::mc2x_catalogue::rowLink( other.key ).empty();	// not installed: OK opens its download page
			if ( !catalogueRow && ( !PlayerFrontEnd::splitPackMission( other.key, pack, stem ) || stem == "gaea_peaks_01" ) )
				continue;
			auto pEntry = std::make_unique<aLocalizedListItem>();
			*pEntry = templateItem;
			pEntry->resize( mapList.width() - mapList.getScrollBarWidth() - 30, pEntry->height() );
			pEntry->setHiddenText( other.key.c_str() );
			pEntry->setText( other.text.c_str() );
			pEntry->sizeToText();
			mapList.AddItem( pEntry.release() );
		}
		if ( group == 0 )
			seedFromCampaign();

	}
	else 
	{
		seedFromFile( "Multi" );
	}

	if ( bSeedSingle )
	{
		if ( group >= static_cast<int>( cachedLists.size() ) )
			cachedLists.resize( group + 1 );
		auto& cache = cachedLists[group];
		cache.built = true;
		cache.rows.clear();
		for ( long i = 0; i < mapList.GetItemCount(); i++ )
		{
			const auto* item = static_cast<const aLocalizedListItem*>( mapList.GetItem( i ) );
			cache.rows.push_back( { item->getHiddenText(), item->getText(), static_cast<long>( item->width() ) } );
		}
	}

	setDefsElementTextureNode( kMpMapKey, 0 );
	if ( bSeedSingle )
		mapList.SelectItem( 0);
	else
		mapList.SelectItem( 1 );
	updateMapInfo();
}

void MPLoadMap::addFile( mc2::czstring pFileName, bool bSeedSingle )
{

	FitIniFile tmp;
	FullPathFileName path;
	path.init( missionPath, pFileName, ".fit" );
	if ( NO_ERR == tmp.open( path ) )
	{
		if ( NO_ERR == tmp.seekBlock( "MissionSettings" ) )
		{
			unsigned long bSingle = 0;
			long result = tmp.readIdULong( "IsSinglePlayer", bSingle );
			bool bSingleResult = (bSingle != 0);
			if ( (result == NO_ERR) && (bSingleResult == bSeedSingle) )
			{

				const std::string mapKey = mc2::mpui::mapStem(pFileName);

								
				
				aLocalizedListItem* pEntry = new aLocalizedListItem();
				*pEntry = templateItem;
				pEntry->resize( mapList.width() - mapList.getScrollBarWidth() - 30, pEntry->height());
				pEntry->setHiddenText( mapKey.c_str() );
				char missionDisplayName[256];
				strcpy(missionDisplayName, "");
				readMapNameFromFile(tmp, mapKey.c_str(), std::span(missionDisplayName).first(255) );
				if (0 == strcmp("", missionDisplayName))
				{
					strcpy(missionDisplayName, mapKey.c_str());
				}
				pEntry->setText( missionDisplayName );
				pEntry->sizeToText();

				if ( !bSingle )
				{
					unsigned long type = 0;
					tmp.readIdULong( "MissionType", type );

					bool bFound = 0;
					// now go looking for the appropriate header
					for ( int i = 0; i < mapList.GetItemCount(); i++ )
					{
						if ( mapList.GetItem( i )->getID()  - IDS_MP_LM_TYPE0 == type )
						{
							pEntry->move( 10, 0 );
							mapList.InsertItem( pEntry, i+1 );
							bFound = true;
						}
					
					}

					if ( !bFound )
					{
						aLocalizedListItem* pHeaderEntry = new aLocalizedListItem();
						*pHeaderEntry = templateItem;
						pHeaderEntry->setText( 	IDS_MP_LM_TYPE0 + type );
						pHeaderEntry->resize( mapList.width() - mapList.getScrollBarWidth() - 30, pHeaderEntry->height());
						pHeaderEntry->sizeToText();
						pHeaderEntry->setID( IDS_MP_LM_TYPE0 + type );
						pHeaderEntry->setState( aListItem::DISABLED );
						mapList.AddItem( pHeaderEntry );
						pEntry->move( 10, 0 );
						mapList.AddItem( pEntry );

					}
				}
				else
					mapList.AddItem( pEntry );
			}
		}
	}
	else
		mc2::fmt::print_err("[MP_LOADMAP] map file open failed: {}\n", mc2::fmt::safe(static_cast<const char*>(path)));
}

void MPLoadMap::seedFromFile( mc2::czstring pFileName )
{
	FullPathFileName path;
	path.init( missionPath, pFileName, ".csv" );

	CSVFile file;
	if ( NO_ERR != file.open( path ) )
	{
		mc2::fmt::print_err("[MP_LOADMAP] mission list open failed: {}\n", mc2::fmt::safe(static_cast<const char*>(path)));
		Assert( 0, 0, "couldn't open multiplayer mission .csv file" );
		return;
	}

	int i = 1; 
	char fileName[255];
	while( true )
	{
		if ( NO_ERR != file.readString( i, 1, fileName, 255 ) )
			break;

		path.init( missionPath, fileName, ".fit" );
		if ( fileExists( path ) )
		{		
			addFile( fileName, false );
		}

		i++;
	}
}

void MPLoadMap::seedFromCampaign()
{
		mc2::NewestSave newest;	// order-independent: (group, completedMissions, name) -- see save_select.h
		std::set<long> completed;	// mission indices of the newest save's own group
		FitIniFile tmpFile;
		char campaignFileName[256];
		campaignFileName[0] = 0;

		for (auto& leafName : mc2::platform::GlobLooseFiles(savePath, "*.fit"))
		{
			char* leaf = leafName.data();
			if (mc2::platform::IsLooseFile((std::string(savePath) + leaf).c_str()))
			{
				FullPathFileName path;
				path.init( savePath, leaf, ".fit" );
				tmpFile.open( path );

				 if ( NO_ERR == tmpFile.seekBlock( "General" ) )
				 {
					 long group = 0, missions = 0;

					tmpFile.readIdLong( "Group", group );
					tmpFile.readIdLong( "CompletedMissions", missions );
					if ( mc2::logistics_save::clampSavedCount( group ).outOfRange ||
					     mc2::logistics_save::clampSavedCount( missions ).outOfRange )
					{
						tmpFile.close();
						continue;
					}
					if (newest.beats(group, missions, leaf))
					{
						campaignFileName[0] = 0;
						tmpFile.readIdString( "CampaignFile", campaignFileName, 255 );
						completed.clear();
						for ( long j = 0; j < missions; ++j )
						{
							char key[64];
							long index = 0;
							mc2::fmt::to_buf(key, "Mission{:d}", mc2::fmt::as_i32(j));
							if ( tmpFile.readIdLong( key, index ) == NO_ERR && index >= 0 )
								completed.insert( index );
						}
					}
					newest.consider( group, missions, leaf );
				 }

				tmpFile.close();


			}
		}

		 if ( newest.valid() )
		 {
			 long group = newest.group;
			 long missions = newest.missions;
			 if ( strlen( campaignFileName ) && ( group || missions ) )
			 {
				FitIniFile campaignFile;
				if ( NO_ERR != campaignFile.open( campaignFileName ) )
					mc2::fmt::print_err("[MP_LOADMAP] campaign file open failed: {}\n", mc2::fmt::safe(campaignFileName));
				else
				{
					for ( int i = 0; i < group+1; i++ )
					{
						char blockName[64];
						mc2::fmt::to_buf(blockName, "Group{:d}", mc2::fmt::as_i32(i));
						if ( NO_ERR == campaignFile.seekBlock( blockName ) )
						{
							long count = 0;
							if ( campaignFile.readIdLong( "MissionCount", count ) != NO_ERR ||
							     mc2::logistics_save::clampSavedCount( count ).outOfRange )
								continue;

							// The campaign loader skips missing mission blocks, and a save indexes the blocks that remain.
							std::vector<bool> exists( static_cast<size_t>( count ) );
							for ( int j = 0; j < count; j++ )
							{
								mc2::fmt::to_buf(blockName, "Group{:d}Mission{:d}", mc2::fmt::as_i32(i), mc2::fmt::as_i32(j));
								exists[j] = NO_ERR == campaignFile.seekBlock( blockName );
							}
							const std::vector<long> listed = mc2::completedBlocks( exists, completed );

							for ( int j = 0; j < count; j++ )
							{
								mc2::fmt::to_buf(blockName, "Group{:d}Mission{:d}", mc2::fmt::as_i32(i), mc2::fmt::as_i32(j));
								if ( NO_ERR == campaignFile.seekBlock( blockName ) )
								{
									if ( i == group && std::ranges::find( listed, static_cast<long>( j ) ) == listed.end() )
										continue;
									char tmpFileName[255] = {};
									const long fileNameResult = campaignFile.readIdString( "FileName", tmpFileName, 255 );
									if ( !mc2::mpui::fitStringUsable( fileNameResult, std::string_view( tmpFileName, sizeof(tmpFileName) ) ) )
										continue;

									aLocalizedListItem* pEntry = new aLocalizedListItem();
									*pEntry = templateItem;
									pEntry->resize( mapList.width() - mapList.getScrollBarWidth() - 20, pEntry->height());
									pEntry->setHiddenText( tmpFileName );
									char displayName[256];
									getMapNameFromFile( tmpFileName, std::span(displayName).first(255) );
									pEntry->setText( displayName );
									pEntry->sizeToText();
									mapList.AddItem( pEntry );
								}
							}
						}
					}
				}
			 }
		 }
}


void MPLoadMap::end()
{
	LogisticsDialog::end();
	cachedLists.clear();
	setDefsElementTextureNode( kMpMapKey, 0 );
	setDefsElementTextureNode( kMpMapKey, 0 );
}

void MPLoadMap::render(int, int )
{
	float color = 0x7f000000;

	if ( enterAnim.isAnimating() && !enterAnim.isDone() )
	{
		float time = enterAnim.getCurrentTime();
		float endTime = enterAnim.getMaxTime();
		if ( endTime )
		{
			color = interpolateColor( 0x00000000, 0x7f000000, time/endTime );
			
		}
	}

	else if ( exitAnim.isAnimating() && !exitAnim.isDone() )
	{
		float time = exitAnim.getCurrentTime();
		float endTime = exitAnim.getMaxTime();
		if ( endTime )
		{
			color = interpolateColor( 0x7f000000, 0x00000000, time/endTime );
			
			
		}
	}

	
	GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
	drawRect( rect, color );

	// The ImGui mapListPage (rendered below) owns the visible list when loaded;
	// the legacy aListBox stays only for input/selection, so don't draw it here
	// or its offset selection box shows under the ImGui list.
	if ((!enterAnim.isAnimating() || enterAnim.isDone() ) && !exitAnim.isAnimating()
		&& !(mapListPage && mapListPage->isLoaded()) )
	{
		mapList.render();
	}
	
	float xOffset = 0;
	float yOffset = 0 ;
	if ( enterAnim.isAnimating() )
	{
		xOffset = enterAnim.getXDelta();
		yOffset = enterAnim.getYDelta();
	}
	else if ( exitAnim.isAnimating() )
	{
		xOffset = exitAnim.getXDelta();
		yOffset = exitAnim.getYDelta();
	}

	LogisticsScreen::render( static_cast<int>(xOffset), static_cast<int>(yOffset) );

	if ( mapListPage && mapListPage->isLoaded() )
	{
		syncMapListPage();
		mapListPage->render( globalX() + static_cast<int>(xOffset), globalY() + static_cast<int>(yOffset) );
	}

}

void MPLoadMap::render()
{
	render(0, 0);
}

int	MPLoadMap::handleMessage( unsigned long message, unsigned long who)
{
	if ( who == RULES_BUTTON_ID )
	{
		rulesRequested = bIsSingle;	// not a dialog exit: the menu opens the rules dialog over this one
		return 1;
	}

	if ( who == YES && bIsSingle )
	{
		if ( selMapName.empty() )
			return 1;	// nothing selected: the list stays up
		// A catalogue row is not installed: OK opens its vetted source page (no download or install here) and the list stays up.
		if ( const auto link = mc2::mc2x_catalogue::rowLink( selMapName ); !link.empty() )
		{
			mc2::platform::OpenUrl( link.c_str() );
			return 1;
		}
	}

	status = who;
	end();
	exitAnim.begin();
	enterAnim.end();

	if ( status == YES )
	{
	}

	if ( RUNNING == status )
	{
		switch ( who )
		{
		case FIRST_BUTTON_ID+2:
			{
				getButton( FIRST_BUTTON_ID+2 )->press( 0 );
				connectionType = 0;
				buttons[indexOfButtonWithID(FIRST_BUTTON_ID+2)].press(!((1 == connectionType) || (2 == connectionType) || (3 == connectionType)));
				buttons[indexOfButtonWithID(FIRST_BUTTON_ID+3)].press(1 == connectionType);
				buttons[indexOfButtonWithID(FIRST_BUTTON_ID+4)].press(2 == connectionType);
				buttons[indexOfButtonWithID(FIRST_BUTTON_ID+5)].press(3 == connectionType);
				return 1;
			}
			break;
		}
	}

	return 0;

}

bool MPLoadMap::isDone()
{
	return bDone;
}

void MPLoadMap::update()
{
	LogisticsDialog::update();
	if ( bIsSingle && packScan.valid() && packScan.wait_for(std::chrono::seconds(0)) == std::future_status::ready )
	{
		packRows = packScan.get();
		cachedLists.clear(); // groups cached before the scan finished may lack pack missions
		for ( const auto& row : packRows )
			if ( std::find(groups.begin(), groups.end(), row.group) == groups.end() )
				groups.push_back(row.group);
		if ( mapListPage )
			mapListPage->setListItems( kMapGroupKey, groups );
	}
	int oldSel = mapList.GetSelectedItem();
	if ( mapListPage && mapListPage->isLoaded() )
	{
		// Clicks land on the visible ImGui list, so drive selection from it and
		// mirror into the legacy list (still the source of truth for map data).
		// The legacy list must NOT also hit-test, or it selects a different row
		// (its geometry differs from the displayed ImGui list).
		mapListPage->update( this, globalX(), globalY() );
		const int selectedGroup = bIsSingle ? mapListPage->getListSelection( kMapGroupKey ) : -1;
		if ( selectedGroup >= 0 && selectedGroup < static_cast<int>(groups.size()) && selectedGroup != group )
		{
			group = selectedGroup;
			seedDialog( true );
			syncMapListPage();
			return;
		}
		const int sel = mapListPage->getListSelection( "game.mcl_mp_loadmap_list0.list.map" );
		if ( sel >= 0 && sel < mapList.GetItemCount() )
			mapList.SelectItem( sel );
	}
	else
	{
		mapList.update();
	}
	int newSel = mapList.GetSelectedItem();
	if ( oldSel != newSel )
		updateMapInfo();

	helpTextID = 0;
	helpTextHeaderID = 0;

	/*
	for ( int i = 0; i < buttonCount; i++ )
	{
		buttons[i].update();
		if ( buttons[i].pointInside( userInput->getMouseX(), userInput->getMouseY() )
			&& userInput->isLeftClick() )
		{
			handleMessage( buttons[i].getID(), buttons[i].getID() );
		}

	}
	*/
}

void MPLoadMap::updateMapInfo()
{
	selMapName.clear();
	for ( const auto* key : {kMpMapNameKey, kMpMissionTypeKey, kMpMaxPlayersKey, kMpMapInfoKey} )
		setDefsElementText( key, "" );
	setDefsElementVisible( kMpMaxPlayersKey, !bIsSingle );
	setDefsElementVisible( kMpInfoOutlineKey, !bIsSingle );	// the single page frames the description only when there is one
	setDefsElementTextureNode( kMpMapKey, 0 );
	int sel = mapList.GetSelectedItem();
	if ( sel != -1 )
	{

		FitIniFile file;
		FullPathFileName path;
		selMapName = mc2::str::from_c((static_cast<aLocalizedListItem*>(mapList.GetItem(sel)))->getHiddenText());
		std::string pack, stem;
		const bool packed = PlayerFrontEnd::splitPackMission( selMapName, pack, stem );
		const auto preview = packed ? mc2::campaign_preview::missionPlan( "mods", pack, stem ) : mc2::campaign_preview::Plan{};
		if ( !packed )
			path.init( missionPath, selMapName.c_str(), ".fit" );

		if ( NO_ERR == file.open( packed ? preview.missionFit.string().c_str() : static_cast<const char*>(path) ) &&
		     NO_ERR == file.seekBlock( "MissionSettings" ) )
		{
			
			char missionName[256];
			missionName[0] = 0;
			bool bRes = 0;

			file.readIdBoolean( "MissionNameUseResourceString", bRes );
			if ( bRes )
			{
				unsigned long lRes = 0;
				if ( NO_ERR == file.readIdULong( "MissionNameResourceStringID", lRes ) )
					cLoadString( lRes, missionName, 255 );
			}
			else
			{
				file.readIdString( "MissionName", missionName, 255 );
			}

			long textureHandle = MissionBriefingScreen::getMissionTGA(
				packed ? stem.c_str() : selMapName.c_str(), true, packed ? &preview : nullptr );
			setDefsElementTextureNode( kMpMapKey, textureHandle );
 
			const char* title = missionName[0] ? missionName : (packed ? stem.c_str() : selMapName.c_str());
			setDefsElementText( kMpMapNameKey, tightColon( mc2msg::message<IDS_MP_LM_MAP_LIST_MAP_NAME>( title ) ) );

			unsigned long type = 0;
			if ( NO_ERR == file.readIdULong( "MissionType", type ) && type <= IDS_MP_LM_TYPE9 - IDS_MP_LM_TYPE0 )
			{
				setDefsElementText( kMpMissionTypeKey, tightColon( mc2msg::message<IDS_MP_LM_MAP_LIST_TYPE>(
					loadResourceString( IDS_MP_LM_TYPE0 + type ) ) ) );
			}
			unsigned long numPlayers = 0;
			if ( !bIsSingle )
			{
				file.readIdULong( "MaximumNumberOfPlayers", numPlayers );
				if ( numPlayers > 0 )
					setDefsElementText( kMpMaxPlayersKey, mc2msg::message<IDS_MP_LM_MAP_LIST_MAX_PLAYERS>( numPlayers ) );
			}

			char blurb[4096];
			blurb[0] = 0;
			long result = file.readIdString("Blurb2", blurb, sizeof(blurb) );
			if (result != NO_ERR) blurb[0] = 0;

			bool tmpBool = false;
			result = file.readIdBoolean("Blurb2UseResourceString", tmpBool);
			if (NO_ERR == result && tmpBool )
			{
				unsigned long tmpInt = 0;
				result = file.readIdULong("Blurb2ResourceStringID", tmpInt);
				if (NO_ERR == result)
				{
					cLoadString( tmpInt, blurb, sizeof(blurb) );
				}
			}

			if ( bIsSingle )
			{
				auto trim = []( std::string_view s ) {
					while ( !s.empty() && ( s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n' ) ) s.remove_prefix( 1 );
					while ( !s.empty() && ( s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n' ) ) s.remove_suffix( 1 );
					return s;
				};
				const std::string_view b = trim( blurb );
				if ( !b.empty() && mc2::str::iequals( b, trim( title ) ) )
					blurb[0] = 0;
				setDefsElementVisible( kMpInfoOutlineKey, blurb[0] && !b.empty() );
			}
			setDefsElementText( kMpMapInfoKey, blurb );
			CObjectives all( 0 );
			if ( NO_ERR == file.seekBlock( "Team0Objectives" ) ) all.Read( &file );
			mc2::loaddetail::cacheGoalsFrom( all, packed ? stem : selMapName );

  

		}

	}
	else
	{
		textObjects[4].setText( "" );
		textObjects[3].setText( "" );
		textObjects[2].setText( "" );
		textObjects[5].setText( "" );
		setDefsElementTextureNode( kMpMapKey, 0 );


	}
}

// Mirrors mapList's current items and selection into the new ImGui defs
// renderer's List element (game.mcl_mp_loadmap_list0.list.map). mapList
// items are always aLocalizedListItem (an aTextListItem), including the
// disabled "type" header rows -- those get mirrored too, just as plain
// rows for now; mapList remains the source of truth for what is
// selectable, this is display-only.
void MPLoadMap::syncMapListPage()
{
	if ( !mapListPage || !mapListPage->isLoaded() )
		return;

	std::vector<std::string> items;
	const long count = mapList.GetItemCount();
	items.reserve( count > 0 ? count : 0 );
	for ( long i = 0; i < count; i++ )
	{
		aListItem* item = mapList.GetItem( i );
		const aTextListItem* textItem = static_cast<const aTextListItem*>( item );
		const char* text = textItem ? textItem->getText() : nullptr;
		items.push_back( text ? text : "" );
	}

	mapListPage->setListItems( "game.mcl_mp_loadmap_list0.list.map", items );
	mapListPage->setListSelection( "game.mcl_mp_loadmap_list0.list.map", static_cast<int>(mapList.GetSelectedItem()) );
}

void MPLoadMap::getMapNameFromFile( mc2::czstring pFileName, std::span<char> missionName )
{
	FullPathFileName path;
	path.init( missionPath, pFileName, ".fit" );

	FitIniFile file;

	// Mod and FST lists can include a .fit that is not a mission or has no name: show the file name instead of asserting.
	missionName[0] = 0;
	if ( NO_ERR != file.open( static_cast<const char*>(path) ) )
	{
		setMapNameToFileName( pFileName, missionName );
		return;
	}

	readMapNameFromFile( file, pFileName, missionName );
}




//////////////////////////////////////////////



//*************************************************************************************************
// end of file ( MPLoadMap.cpp )
