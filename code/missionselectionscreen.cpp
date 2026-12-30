#define MISSIONSELECTIONSCREEN_CPP
/*************************************************************************************************\
MissionSelectionScreen.cpp			: Implementation of the MissionSelectionScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"missionselectionscreen.h"
#include "menu_focus.h"   // ACCESS-10
#include"mechbayscreen.h"
#include"logisticsdata.h"
#include "mc2str.h"
#include "../res/strings.res.h"
#include"missionbriefingscreen.h"
#include"sounds.h"
#include"mc2movie.h"
#include"gamesound.h"
#include "mc2fmt.h"
#include "campaign_shell.h"
#include "utils/mc2log.h"
#include "battle_value_tiers.h"
#include "Gates/gate.h"
#include "file.h"
#include <format>
#include <optional>
#include <string_view>
#include <sstream>

constexpr int VIDEO_RECT = 7;
constexpr int MAP_RECT = 3;
constexpr int MSG_FIRST_MISSION = 100;
constexpr int LB_RECT = 4;
constexpr int RP_TEXT = 4;

// Stock BV tier table (data/defs/ui/battle_value_tiers.fit); nullptr when the file is missing or malformed.
static const mc2bv::tiers::Table* stockTierTable()
{
	static const std::optional<mc2bv::tiers::Table> table = [] () -> std::optional<mc2bv::tiers::Table> {
		File file;
		if ( file.open( "data/defs/ui/battle_value_tiers.fit" ) != NO_ERR ) return std::nullopt;
		std::string text( file.fileSize(), '\0' );
		if ( !text.empty() && file.read( reinterpret_cast<MemoryPtr>( text.data() ), static_cast<long>( text.size() ) ) != static_cast<long>( text.size() ) )
			return std::nullopt;
		std::istringstream in( text );
		return mc2bv::tiers::readTable( in );
	}();
	return table ? &*table : nullptr;
}

// "Tier <name>  (est. <n> C-bills)" for a stock mission; empty when the table has no row (never a crash).
static std::string missionTierLabel( std::string_view missionId )
{
	const mc2bv::tiers::Table* table = stockTierTable();
	if ( !table ) return {};
	const auto at = mc2bv::tiers::findMission( *table, missionId );
	if ( !at ) return {};
	const mc2bv::tiers::Mission& mission = table->missions[*at];
	return std::format( "Tier {}  (est. {} C-bills)", mission.tier, mc2bv::tiers::estimatedCbills( *table, mission ) );
}

MissionSelectionScreen::MissionSelectionScreen(  )
{
	status = RUNNING;
	LogisticsScreen::helpTextArrayID = 3;
	bMovie = nullptr;

	missionCount = 0;
	// pressedButton was left uninitialized -> update() reads garbage at line 177
	// (the `!= -1` guard passes for any non-(-1) value) and indexes
	// missionNames[garbage] -> wild READ crash. Nondeterministic: triggers only
	// when the uninitialized value happens to satisfy the bounds checks, so a
	// rebuild that shifts memory layout can surface it. Init to the "none" sentinel.
	pressedButton = -1;

	memset( missionNames, 0, sizeof( const char* ) * MAX_MISSIONS_IN_GROUP );
	bStop = 0;

	missionDescriptionListBox.setPressFX( -1 );
	missionDescriptionListBox.setHighlightFX( -1 );
	missionDescriptionListBox.setDisabledFX( -1 );
}

MissionSelectionScreen::~MissionSelectionScreen()
{
	if (bMovie)
	{
		bMovie.reset();
		bMovie = nullptr;
	}

	missionDescriptionListBox.destroy();
}

//-------------------------------------------------------------------------------------------------


void MissionSelectionScreen::init( FitIniFile* file )
{
	setLayoutNeeds( { "mcl_cm_layout.fit", 37, 11, 6, 0, 5, false } ); // stock element counts; see LayoutNeeds
	LogisticsScreen::init( *file, "CMStatic", "CMTextEntry", "CMRect", "CMButton" );
	// Route the hover help text (set by LogisticsScreen::update) into the defs help area.
	defsHelpTextKey = "game.mission_selection.text.help_text_area";
	for ( int i= 0; i < buttonCount; i++ )
		buttons[i].setMessageOnRelease();

	missionCount = 0;

	missionDescriptionListBox.init( rects[LB_RECT].left(), rects[LB_RECT].top(),
		rects[LB_RECT].width(), rects[LB_RECT].height() );

	missionDescriptionListBox.setOrange(true);

	// getButton() returns nullptr when a mod layout lacks the id.
	for ( int msg : { MN_MSG_PLAY, MN_MSG_STOP, MN_MSG_PAUSE } )
	{
		if ( aButton* b = getButton( msg ) )
		{
			b->setPressFX( LOG_VIDEOBUTTONS );
			b->setHighlightFX( LOG_DIGITALHIGHLIGHT );
		}
		else
			mc2::fmt::print_err("[MISSION_LAYOUT] file={} missing button ID={}\n", mc2::fmt::safe(file->getFilename()), msg);
	}


}

void MissionSelectionScreen::render(int xOffset, int yOffset )
{
	// Mission overview renders via the defs GuiText (routed in updateListBox);
	// the legacy aListBox is no longer drawn.

	// VIDCOM: composite the decoded video frame THROUGH the defs image (ImGui
	// layer) so it overlays the notransmission fallback, instead of the old gos
	// quad which drew underneath the defs overlay. Passing 0 when nothing is
	// playing clears the override so the element shows the notransmission art.
	if ( !xOffset && !yOffset )
	{
		const char* vidcom = "game.mission_selection.image.no_transmission_thing";
		if ( bMovie && bMovie->isPlaying() && bMovie->getTextureHandle() )
			setDefsElementGosTexture( vidcom, bMovie->getTextureHandle() );
		else
			setDefsElementGosTexture( vidcom, 0 );
	}

	LogisticsScreen::render( xOffset, yOffset );
	if ( !xOffset && !yOffset )
	{
		/*
		gos_VERTEX v[4];

		for( int i = 0; i < 4; i++ )
		{
			v[i].argb = 0xffffffff;
			v[i].frgb = 0;
			v[i].rhw = .5;
			v[i].u = 0.f;
			v[i].v = 0.f;
			v[i].x = rects[VIDEO_RECT].left()+1 + xOffset;
			v[i].y = rects[VIDEO_RECT].top()+1 + yOffset;
			v[i].z = 0.f;
		}

		v[2].x = v[3].x = v[0].x + rects[VIDEO_RECT].width()-2;
		v[2].y = v[1].y = v[0].y + rects[VIDEO_RECT].height()-2;

		v[2].u = v[3].u = 1.0f;
		v[2].v = v[1].v = 1.0f;

		gos_SetRenderState( gos_State_Texture,  videoTexture );
		gos_DrawQuads( v, 4 );
		gos_SetRenderState( gos_State_Texture,  0 );
		*/

		// bMovie->render() (gos quad) removed — the frame now composites via the
		// defs VIDCOM image above. bMovie->update() still decodes each frame.
	}


	operationScreen.render( xOffset, yOffset );


}

// Defs page key of the active campaign operation layout ("mcl_cm_op1_2.fit" -> "game.mcl_cm_op1_2").
static std::string operationPageKey()
{
	std::string stem = LogisticsData::instance->getCurrentOperationFileName();
	const size_t dot = stem.rfind( '.' );
	if ( dot != std::string::npos )
		stem.resize( dot );
	for ( char& c : stem )
		c = static_cast<char>( std::tolower( static_cast<unsigned char>( c ) ) );
	return "game." + stem;
}

// The generic sample/placeholder layouts carry a marker positioned for a stock planet, not for the campaign using them.
static bool operationLayoutIsGenericPlaceholder()
{
	const std::string key = operationPageKey();
	return key.rfind( "game.mcl_cm_op_sample", 0 ) == 0 || key.rfind( "game.mcl_cm_opgeneric", 0 ) == 0;
}

void MissionSelectionScreen::update()
{
	if (!playedLogisticsTune)
	{
		soundSystem->playDigitalMusic(LogisticsData::instance->getCurrentMissionTune().value_or(-1));
		playedLogisticsTune = true;
	}

	if ( bStop )
	{
		if ( bMovie )
			bMovie->stop();
		bStop = false;
	}

	if ( bMovie )
		bMovie->update();

	mc2::menufocus::setGroup( this, &operationScreen, hasDefsUiPage() && operationScreen.hasDefsUiPage() );
	LogisticsScreen::update();
	operationScreen.update();

	// More than six open missions: PgUp / PgDn, or the wheel over the map, turn the page inside the six markers.
	if ( status == RUNNING && LogisticsData::instance->missionPageCount() > 1 )
	{
		const long wheel = rects[MAP_RECT].pointInside( userInput->getMouseX(), userInput->getMouseY() ) ? userInput->getMouseWheelDelta() : 0;
		const bool back = wheel > 0 || gos_GetKeyStatus( KEY_PRIOR ) == KEY_PRESSED;
		if ( back || wheel < 0 || gos_GetKeyStatus( KEY_NEXT ) == KEY_PRESSED )
		{
			LogisticsData::instance->cycleMissionPage( back ? -1 : 1 );
			showPage( true );
		}
	}

	long oldButton = -1;
	int highlightButton = -1;

	// ACCESS-10: Enter/Space on a keyboard-focused marker presses it as a click would, so the loop below selects the mission.
	unsigned long keyboardId = 0;
	if ( mc2::menufocus::takeActivated( &operationScreen, keyboardId ) )
		for ( int i = 0; i < operationScreen.buttonCount; i++ )
			if ( operationScreen.buttons[i].isShowing() && operationScreen.buttons[i].isEnabled()
				&& static_cast<unsigned long>( operationScreen.buttons[i].getID() ) == keyboardId )
				operationScreen.buttons[i].press( true );

	long mouseX = userInput->getMouseX();
	long mouseY = userInput->getMouseY();

	unsigned long highlightColor = 0;

	for ( int i = 0; i < operationScreen.buttonCount; i++ )
	{
		if ( operationScreen.buttons[i].isShowing() )
		{
			if ( operationScreen.buttons[i].pointInside( mouseX, mouseY ) )
			{
				highlightButton = i;
				highlightColor = operationScreen.buttons[i].getColor( );
				// The defs operation page dispatches to a base no-op handler;
				// this screen owns the marker's persistent selection state.
				if ( operationScreen.defsUiPageUsable()
					&& operationScreen.buttons[i].isEnabled() && userInput->isLeftClick() )
					operationScreen.buttons[i].press( true );
			}

			if ( operationScreen.buttons[i].isPressed() && i != pressedButton )
			{
				if ( handleMessage( 0, operationScreen.buttons[i].getID() ) )
					break;	// setMission put the old marker back and showed why
				oldButton = pressedButton;
				pressedButton = i;
				break;
			}
		}
	}

	if ( oldButton != -1 )
		operationScreen.buttons[oldButton].press( 0 );

	missionDescriptionListBox.update();

	// Use >= 0 (not != -1): any negative index, not just the -1 sentinel, must
	// be rejected before missionNames[pressedButton] or it reads before the array.
	if ( pressedButton >= 0 && pressedButton < missionCount
		&& pressedButton < MAX_MISSIONS_IN_GROUP && missionNames[pressedButton] )
	{
		const std::string friendly = LogisticsData::instance->getMissionFriendlyName( missionNames[pressedButton] );
		if (operationScreen.textCount > 0) operationScreen.textObjects[0].setText( friendly );
		// The defs page draws its own caption element (previewing a stock mission name); feed it the active mission.
		operationScreen.setDefsElementText( operationPageKey() + ".text.text", friendly );
//		if ( highlightColor )
//			operationScreen.textObjects[0].setColor( highlightColor );
	}
	else
	{
		if (operationScreen.textCount > 0) operationScreen.textObjects[0].setText( "" );
		operationScreen.setDefsElementText( operationPageKey() + ".text.text", "" );
	}

	if ( LogisticsData::instance->skipLogistics() ) // the launch button
	{
		buttons[5].showGUIWindow( 1 );
	}
	else
		buttons[5].showGUIWindow( 0 );

	

}

void MissionSelectionScreen::begin()
{
	status = RUNNING;
	playedLogisticsTune = false;

	if ( fadeInTime )
		operationScreen.beginFadeIn( fadeInTime );

	// initialize the operation
	const std::string operationFile = LogisticsData::instance->getCurrentOperationFileName();

	FullPathFileName fileName;
	fileName.init( artPath, operationFile.c_str(), ".fit" );

	FitIniFile file;
	if ( NO_ERR != file.open( fileName ) )
	{
		char errorStr[256];
		(*std::format_to_n( errorStr, sizeof(errorStr) - 1, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(fileName)) ).out = '\0');
		Assert( 0, 0, errorStr );
		missionCount = 0;
		memset( missionNames, 0, sizeof( missionNames ) );
		pressedButton = -1;
		for ( int i = 0; i < operationScreen.buttonCount; i++ )
			operationScreen.buttons[i].showGUIWindow( 0 );
		operationScreen.removeAllChildren( false );
		operationScreen.clear();
		updateListBox( errorStr );
		textObjects[RP_TEXT].setText( "" );
		setDefsElementText( "game.mission_selection.text.cbills_readout", "" );
		if ( aButton* next = getButton( MB_MSG_NEXT ) )
			next->disable( true );
		if ( bMovie )
		{
			bMovie->stop();
			bMovie.reset();
			bMovie = nullptr;
		}
		return;
	}
	if ( aButton* next = getButton( MB_MSG_NEXT ) )
		next->disable( false );
	
	operationScreen.moveTo( 0, 0 );
	operationScreen.init( file, "Static", "Text", "Rect", "Button" );
	if (operationScreen.textCount == 0)
		mc2::fmt::print_err("[MISSION_LAYOUT] file={} missing caption text\n", mc2::fmt::safe(file.getFilename()));
	
	operationScreen.moveTo( rects[MAP_RECT].left(), 
							rects[MAP_RECT].top() );


	
	//If there is one already here, cause we loaded a savegame or something,
	// Toss it to prevent leaking from the system Heap!
	if (bMovie)
	{
		bMovie->stop();
		bMovie.reset();
		bMovie = nullptr;
	}

	const std::string videoFile = LogisticsData::instance->getCurrentVideoFileName();
	if ( !videoFile.empty() )
	{
		FullPathFileName videoName;
		videoName.init( moviePath, videoFile.c_str(), ".bik" );

		if (fileExists(videoName) || fileExistsOnCD(videoName))
		{
			// rects[VIDEO_RECT] is already in screen-space (the .fit
			// layout file is authored against the game's 800x600
			// logical coordinate system, which the renderer maps to
			// the actual window). An earlier fix here added MAP_RECT
			// on top, which double-counted after video_open was fixed
			// to preserve the origin — pushed the briefing behind the
			// objectives pane. Use VIDEO_RECT as-is.
			RECT movieRect;
			movieRect.left = rects[VIDEO_RECT].left()+1;
			movieRect.top = rects[VIDEO_RECT].top()+1;
			movieRect.right = movieRect.left + rects[VIDEO_RECT].width()-2;
			movieRect.bottom = movieRect.top + rects[VIDEO_RECT].height()-2;
		
			bMovie = std::make_unique_for_overwrite<MC2Movie>();
			bMovie->init(videoName,movieRect,true);

			if (Environment.Renderer == 3)
			{
				//DO NOT show the movies by default in software.
				// It will still work, if they hit play.
				bMovie->stop();
			}

			if ( LogisticsData::instance->getVideoShown() )
				bMovie->stop();

			LogisticsData::instance->setVideoShown( );
		}
	}

	LogisticsData::instance->showPageOfCurrentMission();   // the list opens on the page that holds the pick
	showPage();
}

// Fills the six markers from the current page of open missions (one page unless more than six are open).
void MissionSelectionScreen::showPage( bool keepPick )
{
	missionCount = MAX_MISSIONS_IN_GROUP;
	int result = LogisticsData::instance->getCurrentMissions( missionNames, missionCount );
	if ( result != NO_ERR )
	{
		missionCount = 0;
		memset( missionNames, 0, sizeof( missionNames ) );
		pressedButton = -1;
		for ( int i = 0; i < operationScreen.buttonCount; i++ )
			operationScreen.buttons[i].showGUIWindow( 0 );
		operationScreen.removeAllChildren( false );
		operationScreen.clear();
		updateListBox( "Too many missions in this group; at most 6 missions can be shown." );
		textObjects[RP_TEXT].setText( "" );
		setDefsElementText( "game.mission_selection.text.cbills_readout", "" );
		if ( aButton* next = getButton( MB_MSG_NEXT ) )
			next->disable( true );
		if ( bMovie )
		{
			bMovie->stop();
			bMovie.reset();
			bMovie = nullptr;
		}
		return;
	}

	const std::string selMissionName = LogisticsData::instance->getCurrentMission();
	pressedButton = -1;
	bool bPressed = 0;
    int i = 0;
	for ( i = 0; i < missionCount; i++ )
	{
		if ( i >= operationScreen.buttonCount )
		{
			Assert( 0, 0, "not enough buttons on the operation screen" );
			break;
		}
		else
		{
			if ( LogisticsData::instance->missionPageCount() > 1 )
			{
				operationScreen.buttons[i].showGUIWindow( 1 );   // a shorter last page hid it
				operationScreen.buttons[i].press( false );
			}
			operationScreen.buttons[i].setID( MSG_FIRST_MISSION + i );
			operationScreen.buttons[i].setPressFX( LOG_SELECT );
			bool selectable = LogisticsData::instance->getMissionAvailable( missionNames[i] );
			if ( !selectable )
				operationScreen.buttons[i].disable( true );
			else
			{
				operationScreen.buttons[i].disable( false );
				if ( mc2::str::iequals( selMissionName, mc2::str::from_c( missionNames[i] ) ) )
				{
					operationScreen.buttons[i].press( true );
					if ( handleMessage( 0, MSG_FIRST_MISSION + i ) == 0 )
					{
						bPressed = 1;
						pressedButton = i;
					}
					else
						operationScreen.buttons[i].press( false );
				}
				if ( !bPressed && selMissionName.empty() )
				{
					operationScreen.buttons[i].press( true );
					if ( handleMessage( 0, MSG_FIRST_MISSION + i ) == 0 )
					{
						bPressed = 1;
						pressedButton = i;
					}
					else
						operationScreen.buttons[i].press( false );
				}
			}
		}

	}

	// The current mission was refused (its marker is off): fall back to the first marker that can be selected.
	// A page turn leaves the player's pick alone while that mission is still open, even when it is on another page.
	const bool keepOther = keepPick && !selMissionName.empty() && LogisticsData::instance->getMissionAvailable( selMissionName.c_str() );
	for ( int k = 0; !bPressed && !keepOther && k < missionCount && k < operationScreen.buttonCount; k++ )
	{
		if ( !operationScreen.buttons[k].isEnabled() )
			continue;
		operationScreen.buttons[k].press( true );
		if ( handleMessage( 0, MSG_FIRST_MISSION + k ) == 0 )
		{
			bPressed = 1;
			pressedButton = k;
		}
		else
			operationScreen.buttons[k].press( false );
	}
	if ( keepOther && !bPressed )
		updateListBox();   // the page number

	for ( ; i < operationScreen.buttonCount; i++ )
	{
		operationScreen.buttons[i].showGUIWindow( 0 );
	}

	// A single-mission group has nothing to pick: on a generic layout its marker would sit over stock art.
	if ( missionCount == 1 && LogisticsData::instance->missionPageCount() == 1 && operationLayoutIsGenericPlaceholder() && operationScreen.buttonCount > 0 )
	{
		operationScreen.buttons[0].showGUIWindow( 0 );
		operationScreen.setDefsElementVisible( operationPageKey() + ".button.mission_2", false );
	}

	bStop = 0;
}

void MissionSelectionScreen::end()
{
	mc2::menufocus::setGroup( this, &operationScreen, false );
	if ( bMovie )
	{
		bMovie->stop();

		bMovie.reset();
		bMovie = nullptr;
	}

	beginFadeOut( 0 );
}

int MissionSelectionScreen::handleMessage( unsigned long msg, unsigned long who )
{
	if ( who >= MSG_FIRST_MISSION && who < MSG_FIRST_MISSION + MAX_MISSIONS_IN_GROUP )
	{
		if ( !setMission( who - MSG_FIRST_MISSION ) )
			return 1;
	}
	
	switch( who )
	{
	case MB_MSG_NEXT:
		status = NEXT;
		break;

	case MB_MSG_PREV:
		status = PREVIOUS;
		break;

	case MN_MSG_PLAY:
		if ( bMovie )
			bMovie->restart();
		if (aButton* b = getButton( MN_MSG_STOP )) b->press( 0 );
		if (aButton* b = getButton( MN_MSG_PAUSE )) b->press( 0 );
		break;
	case MN_MSG_STOP:
		if ( bMovie )
			bMovie->stop();
		bStop = true;
		break;

	case MN_MSG_PAUSE:
	{
		aButton* b = getButton(who);
		if (!b) break;
		if ( !b->isPressed() )
		{
			if ( bMovie )
				bMovie->pause(0);
			b->press(false);
		}
		else
		{
			if ( bMovie )
				bMovie->pause(1);
			b->press(true);
		}


		break;

	}
	case MB_MSG_MAINMENU:
		status = MAINMENU;
		break;
	}

	return 0;

}

bool MissionSelectionScreen::setMission( int whichOne )
{
	if ( whichOne < 0 || whichOne >= missionCount || whichOne >= MAX_MISSIONS_IN_GROUP || !missionNames[whichOne] )
		return false;
	const char* missionName = missionNames[whichOne];
	if ( !LogisticsData::instance->setCurrentMission( missionName ) )
	{
		if ( whichOne < operationScreen.buttonCount )
			operationScreen.buttons[whichOne].press( false );
		if ( pressedButton >= 0 && pressedButton < operationScreen.buttonCount )
			operationScreen.buttons[pressedButton].press( true );
		const std::string message = std::format( "Couldn't open mission {}", mc2::fmt::safe( missionName ) );
		setDefsElementText( "game.mission_selection.runtime_text.current_mission_name", "" );
		setDefsElementText( "game.mission_selection.runtime_text.current_mission_blurb", message.c_str() );
		if ( operationScreen.textCount > 0 )
			operationScreen.textObjects[0].setText( message );
		operationScreen.setDefsElementText( operationPageKey() + ".text.text", message );
		return false;
	}
	MC2_LOG( Ui, Info, "[MISSION_SELECT] marker={:d} mission={}", mc2::fmt::as_i32( whichOne ), mc2::fmt::safe( missionName ) );

	char text[64];
	(*std::format_to_n( text, sizeof(text) - 1, "{} ", mc2::shell::grouped( std::to_string( LogisticsData::instance->getCBills() ) ) ).out = '\0');
	textObjects[RP_TEXT].setText( text );
	setDefsElementText( "game.mission_selection.text.cbills_readout", text );


	updateListBox();
	return true;

}

static std::string formatMissionBlurb( std::string text )
{
	// Imported campaign blurbs keep source dividers and " / " line breaks.
	std::string out;
	for ( std::size_t i = 0; i < text.size(); )
	{
		if ( text.compare( i, 3, " / " ) == 0 ) { out += '\n'; i += 3; continue; }
		if ( text[i] == '-' && i + 2 < text.size() && text[i + 1] == '-' && text[i + 2] == '-' )
		{
			while ( i < text.size() && text[i] == '-' ) ++i;
			continue;
		}
		if ( text[i] == '*' && i + 2 < text.size() && text[i + 1] == '*' && text[i + 2] == '*' )
		{
			while ( i < text.size() && text[i] == '*' ) ++i;
			continue;
		}
		out += text[i++];
	}
	return out;
}

void MissionSelectionScreen::updateListBox( const char* message )
{
	missionDescriptionListBox.removeAllItems( true );

	// Leave the legacy aListBox EMPTY (it is auto-rendered by the aObject system,
	// so emptying it is the only reliable way to stop the old text drawing).

	// Pure-ImGui path: route name + description into the converter's pre-generated
	// runtime_text defs elements (runtimeTextBinding = mission.selection.descriptionList).
	std::string mn;
	std::string md;
	if ( message )
		md = message;
	else
	{
		mn = LogisticsData::instance->getCurrentMissionFriendlyName();
		md = formatMissionBlurb( LogisticsData::instance->getCurrentMissionDescription() );
		// Tier/estimate text is developer-only (owner 12-18): shown just under MC2_DEV_SHELL.
		if ( mc2::gate::get<"MC2_DEV_SHELL">() )
		if ( const std::string tier = missionTierLabel( LogisticsData::instance->getCurrentMission() ); !tier.empty() )
			md = tier + "\n" + md;
		if ( const int pages = LogisticsData::instance->missionPageCount(); pages > 1 )
			md = std::format( "Page {}/{}  (PgUp / PgDn, or the wheel over the map)\n{}", LogisticsData::instance->missionPageIndex() + 1, pages, md );
	}
	setDefsElementText( "game.mission_selection.runtime_text.current_mission_name", mn.c_str() );
	setDefsElementText( "game.mission_selection.runtime_text.current_mission_blurb", md.c_str() );







}


//*************************************************************************************************
// end of file ( MissionSelectionScreen.cpp )
