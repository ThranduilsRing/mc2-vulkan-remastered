#include "Platform/FileSystem.hpp"
#include "Platform/NativeFile.hpp"
#include "logistics_save_version.h"
#include "campaign_shell.h"
#include "save_delete_target.h"
#include "save_staged.h"
#include "Platform/Dialog.hpp"
#include <array>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <memory>
#include <fstream>
#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
#include <cstdlib>
#include <cstring>
#include <cctype>
#define LOGISTICSDIALOG_CPP
/*************************************************************************************************\
LogisticsDialog.cpp			: Implementation of the LogisticsDialog component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"logisticsdialog.h"
#include "menu_focus.h"   // ACCESS-10: a keyboard-focused button owns Enter
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "campaign_preview.h"
#include "imgui.h"
#include "vfs.h"
#include "mc2str.h"
#include"abutton.h"
#include"inifile.h"
#include"mclib.h"
#include"platform_windows.h"
#include "../res/strings.res.h"
#include "resource_messages.h"
#include"aedit.h"
#include"logisticsdata.h"
#include "Platform/StackAllocation.hpp"
#include"missionbriefingscreen.h"
#include"sounds.h"
#include"gamesound.h"
#include"UiDefs.h"
#include "mc2fmt.h"
#include "feedback_log.h"
#include "file_pick_state.h"
#include "menu_save.h"

// "Load from file": the native open dialog answers on its own thread; the Load menu arms it on open and disarms it on close.
static mc2::ui::FilePickState g_filePick;
// "Export": the native save-as dialog, the same way.
static mc2::ui::FilePickState g_exportPick;
// The money in a save's line reads with separators like everywhere else: the number the message just printed is replaced by its grouped form.
static std::string withSeparators( std::string line, long value )
{
	const std::string plain = std::to_string( value );
	const auto at = line.rfind( plain );
	if ( at != std::string::npos ) line.replace( at, plain.size(), mc2::shell::grouped( plain ) );
	return line;
}

std::unique_ptr<LogisticsOKDialog> LogisticsOKDialog::s_instance = nullptr;
std::unique_ptr<LogisticsSaveDialog> LogisticsSaveDialog::s_instance = nullptr;
LogisticsVariantDialog* LogisticsVariantDialog::s_instance = nullptr;
std::unique_ptr<LogisticsOneButtonDialog> LogisticsOneButtonDialog::s_instance = nullptr;
std::unique_ptr<LogisticsLegalDialog> LogisticsLegalDialog::s_instance = nullptr;

extern long SaveGameVersionNumber;

constexpr int DELETE_BUTTON = 40;
constexpr int MAP_STATIC = 10;

// Keys for the v2 mcl_sm.fit page (LogisticsSaveDialog).
static const char* const kSvEditKey =
    "game.mcl_sm.editbox.editable_text_for_saved_game_name_goes_here";
static const char* const kSvTitleKey =
    "game.mcl_sm.text.main_header_text_save_game_should_say_load_game_for_load_game_dialog";
static const char* const kSvActionBtnKey =
    "game.mcl_sm.button.save_button_this_should_say_load_for_load_mission_dialog";
static const char* const kSvListKey =
    "game.mcl_sm.text.text_above_saved_game_list_reads_saved_game_list";
static const char* const kSvInfoKey =
    "game.mcl_sm.text.info_for_saved_game_goes_in_here";
// Keys for the v2 mcl_sv.fit page (LogisticsVariantDialog: mech-lab variant save).
static const char* const kSvVariantEditKey =
    "game.mcl_sv.editbox.editable_text_for_saved_game_name_goes_here";
static const char* const kSvVariantListKey = "game.mcl_sv.list.game_list";
static const char* const kSvVariantTitleKey =
    "game.mcl_sv.text.main_header_text_save_variant";
static const char* const kSvVariantPromptKey =
    "game.mcl_sv.text.text_above_saved_variant_list_reads_variant_list";
static const char* const kSvMapKey =
    "game.mcl_sm.image.this_static_defines_the_area_that_the_tac_map_should_go_into";


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

void LogisticsDialog::begin()
{
	enterAnim.begin();
	exitAnim.end();
	status = RUNNING;
	bDone = 0;
	resetDefsKeyboardFocus();   // A reused question must not inherit the previous answer.
	enterCancels = false;
	escapeFromField = false;
	soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );


	gos_KeyboardFlush();

}

LogisticsDialog::LogisticsDialog()
{
	oldFont = -1;
	escapeFromField = false;
}

//-------------------------------------------------------------------------------------------------

void LogisticsDialog::end()
{
	enterAnim.end();
	exitAnim.begin();
	gos_EnableIME( false );

	if ( oldFont != -1 )
	{
		if ( textCount )
			textObjects[0].font.init( oldFont );

	}


}

void LogisticsDialog::setFont( int newFontResID )
{
	if ( textCount )
	{
		oldFont = textObjects[0].font.getFontID();
		textObjects[0].font.init( newFontResID );
	}
}

//-------------------------------------------------------------------------------------------------

void		LogisticsDialog::render()
{
	// Modal dialogs (incl. the in-mission quit prompt) must NOT be shrunk by the
	// bottom-band HUD-fit scale: the dialog body sits above the 60%-height gate
	// and the buttons below it, so the gate tore the dialog at the seam. Exempt
	// every draw recorded by this render. (No-op in logistics where scale is off.)
	gos_SetHudScaleExempt(true);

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

	gos_SetHudScaleExempt(false);
}


//-------------------------------------------------------------------------------------------------

// PAUSE-IMGUI-SLICE-3: anim/latch half of update() only — the ImGui confirm
// dialog replaces the legacy input half (rect hit-test, click-outside, keys).
void		LogisticsDialog::updateAnimsOnly()
{
	enterAnim.update();
	exitAnim.update();

	if ( exitAnim.isDone() )
		bDone = true;
}

//-------------------------------------------------------------------------------------------------

void		LogisticsDialog::update()
{
	update(true);
}

void LogisticsDialog::update(bool dismissOnOutsideClick)
{
	enterAnim.update();
	exitAnim.update();

	if ( exitAnim.isDone() )
			bDone = true;

	// hack for some reason we don't get here from the zone
	userInput->mouseOn();
	userInput->setMouseCursor( mState_NORMAL );

	bool bFocus = isAnyDefsEditBoxFocused();
	if ( !bFocus )
	{
		for ( int i = 0; i < editCount; i++ )
		{
			if ( edits[i].hasFocus() )
				bFocus = true;
		}
	}


	if ( enterAnim.isDone() )
		LogisticsScreen::update();

	if ( dismissOnOutsideClick && userInput->leftMouseReleased()
		&& enterAnim.isDone()
		&& !inside( userInput->getMouseX(), userInput->getMouseY() )
		&& !inside( userInput->getMouseDragX(), userInput->getMouseDragY() ) )
	{
		handleMessage( 0, NO );
	}

	
	if ( !bFocus && enterAnim.isDone() && !mc2::menufocus::ownsEnter( this ) )
	{
		if ( gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED )
		{
			const long answer = enterCancels ? NO : YES;
			if ( getButton( answer ) )
			{
				if ( getButton( answer )->isEnabled() )
					handleMessage( aMSG_LEFTMOUSEDOWN, answer );

			}
			else
				handleMessage( aMSG_LEFTMOUSEDOWN, answer );
			
		}
	}
	if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_PRESSED && bFocus )
		escapeFromField = true;
	if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED )
		{
			if ( escapeFromField )
				escapeFromField = false;	// the focused text field took this Escape (order 1575); the page stays
			else if ( getButton( NO /*MB_MSG_MAINMENU*/ ) )
			{
				if ( getButton( NO )->isEnabled() )
					handleMessage( aMSG_LEFTMOUSEDOWN, NO );
			}
			else
				handleMessage( aMSG_LEFTMOUSEDOWN, NO );
		}
	


}
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------


LogisticsOKDialog::LogisticsOKDialog(  )
{
}

//-------------------------------------------------------------------------------------------------

LogisticsOKDialog::~LogisticsOKDialog()
{
}

//-------------------------------------------------------------------------------------------------


int LogisticsOKDialog::init( FitIniFile& file )
{
	if ( !s_instance )
	{
		s_instance = std::make_unique_for_overwrite<LogisticsOKDialog>();
		(static_cast<LogisticsScreen*>(s_instance.get()))->init( file, "Static", "Text", "Rect", "Button", "Edit" );

		file.seekBlock( "EnterAnim" );
		s_instance->enterAnim.init( &file, "" );
		file.seekBlock( "LeaveAnim" );
		s_instance->exitAnim.init( &file, "" );

		for ( int i = 0; i < s_instance->buttonCount; i++ )
			s_instance->buttons[i].setMessageOnRelease();

		s_instance->oldFont = s_instance->textObjects[0].font.getFontID();

	}

	return 0;
}

//-------------------------------------------------------------------------------------------------

int LogisticsOKDialog::handleMessage( unsigned long, unsigned long who )
{
	status = who;
	exitAnim.begin();
	enterAnim.end();

	return 0;
}

//-------------------------------------------------------------------------------------------------

void	LogisticsOKDialog::setText( int textID, int CancelButton, int OKButton )
{
	textObjects[0].setText( textID );
	setDefsElementText( "game.mcl_dialog.text.text", textObjects[0].textString() );
	mc2::feedback::note("box", textID, textObjects[0].textString());
	buttons[0].setText( CancelButton );
	buttons[1].setText( OKButton );
	// the defs labels too: a question that set its own labels (setText with strings) must not leave them on the next one
	char buttonText[256] = {};
	cLoadString( CancelButton, buttonText, sizeof(buttonText) );
	setDefsElementText( "game.mcl_dialog.button.cancel_button", buttonText );
	cLoadString( OKButton, buttonText, sizeof(buttonText) );
	setDefsElementText( "game.mcl_dialog.button.okay_button", buttonText );
}

void				LogisticsOKDialog::setText( mc2::czstring mainText )
{
	textObjects[0].setText( mainText );
	// the defs page draws the fit's static prompt ("quit") unless its text element is overridden too
	setDefsElementText( "game.mcl_dialog.text.text", textObjects[0].textString() );
	mc2::feedback::note("box", -1, textObjects[0].textString());
}


void				LogisticsOKDialog::setText( mc2::czstring mainText, mc2::czstring cancelLabel, mc2::czstring okLabel )
{
	setText( mainText );
	setDefsElementText( "game.mcl_dialog.button.cancel_button", cancelLabel );
	setDefsElementText( "game.mcl_dialog.button.okay_button", okLabel );
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------


LogisticsOneButtonDialog::LogisticsOneButtonDialog(  )
{
}

//-------------------------------------------------------------------------------------------------

LogisticsOneButtonDialog::~LogisticsOneButtonDialog()
{
}

//-------------------------------------------------------------------------------------------------


int LogisticsOneButtonDialog::init( FitIniFile& file )
{
	if ( !s_instance )
	{
		s_instance = std::make_unique_for_overwrite<LogisticsOneButtonDialog>();
		(static_cast<LogisticsScreen*>(s_instance.get()))->init( file, "Static", "Text", "Rect", "Button", "Edit" );

		file.seekBlock( "EnterAnim" );
		s_instance->enterAnim.init( &file, "" );
		file.seekBlock( "LeaveAnim" );
		s_instance->exitAnim.init( &file, "" );

		for ( int i = 0; i < s_instance->buttonCount; i++ )
			s_instance->buttons[i].setMessageOnRelease();

		s_instance->oldFont = s_instance->textObjects[0].font.getFontID();

	}

	return 0;
}


//-------------------------------------------------------------------------------------------------

int LogisticsLegalDialog::init( FitIniFile& file )
{
	if ( !s_instance )
	{
		s_instance = std::make_unique_for_overwrite<LogisticsLegalDialog>();
		(static_cast<LogisticsScreen*>(s_instance.get()))->init( file, "Static", "Text", "Rect", "Button", "Edit" );

		file.seekBlock( "EnterAnim" );
		s_instance->enterAnim.init( &file, "" );
		file.seekBlock( "LeaveAnim" );
		s_instance->exitAnim.init( &file, "" );

		for ( int i = 0; i < s_instance->buttonCount; i++ )
			s_instance->buttons[i].setMessageOnRelease();
	}

	return 0;
}



//-------------------------------------------------------------------------------------------------

int LogisticsOneButtonDialog::handleMessage( unsigned long, unsigned long who )
{
	status = who;
	exitAnim.begin();
	enterAnim.end();
	buttonLabelSet = false;

	return 0;
}

//-------------------------------------------------------------------------------------------------

void	LogisticsOneButtonDialog::setText( int textID, int CancelButton, int OKButton )
{
	textObjects[0].setText( textID );
	buttons[0].setText( CancelButton );
//	buttons[1].setText( OKButton );
	setDefsElementText( "game.mcl_dialog_onebutton.text.text", textObjects[0].textString() );
	mc2::feedback::note("box", textID, textObjects[0].textString());
	char buttonText[256] = {};
	cLoadString( CancelButton, buttonText, sizeof(buttonText) );
	setDefsElementText( "game.mcl_dialog_onebutton.button.cancel_okay_whatever_button", buttonText );
	buttonLabelSet = true;
}

void				LogisticsOneButtonDialog::setText( mc2::czstring mainText )
{
	textObjects[0].setText( mainText );
	if (this == LogisticsLegalDialog::instance()) {
		setDefsElementText("game.mcl_dialoglegal.text.legal_info", mainText);
		setDefsElementText("game.mcl_dialoglegal.text.main_header", "MECHCOMMANDER 2");
		setDefsElementText("game.mcl_dialoglegal.button.accept_button", "OK");
	} else {
		if ( !buttonLabelSet )
		{
			buttons[0].setText( IDS_DIALOG_OK );
			char buttonText[256] = {};
			cLoadString( IDS_DIALOG_OK, buttonText, sizeof( buttonText ) );
			setDefsElementText( "game.mcl_dialog_onebutton.button.cancel_okay_whatever_button", buttonText );
		}
		setDefsElementText( "game.mcl_dialog_onebutton.text.text", textObjects[0].textString() );
	}
	mc2::feedback::note("box", -1, textObjects[0].textString());
}


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

void LogisticsOneButtonDialog::begin()
{
	LogisticsDialog::begin();
	buttonLabelSet = false;
}

//-------------------------------------------------------------------------------------------------

void LogisticsOneButtonDialog::setPlayerLeftText( mc2::czstring playerName )
{
	const std::string formatStr = mc2msg::message<IDS_PLAYER_LEFT>( playerName );
	setText( IDS_PLAYER_LEFT, IDS_DIALOG_OK, IDS_DIALOG_OK );
	setText( formatStr.c_str() );
}

LogisticsSaveDialog::LogisticsSaveDialog(  ) 
{
}

//-------------------------------------------------------------------------------------------------

LogisticsSaveDialog::~LogisticsSaveDialog()
{
	gameListBox.destroy();
}

//-------------------------------------------------------------------------------------------------

int LogisticsSaveDialog::init( FitIniFile& file )
{
	if ( !s_instance  )
	{
		s_instance = std::make_unique<LogisticsSaveDialog>();
		(static_cast<LogisticsScreen*>(s_instance.get()))->init( file, "Static", "Text", "Rect", "Button" );

		file.seekBlock( "InAnim" );
		s_instance->enterAnim.init( &file, "" );
		file.seekBlock( "OutAnim" );
		s_instance->exitAnim.init( &file, "" );

		s_instance->gameListBox.init( s_instance->rects[1].globalX(), 
			s_instance->rects[1].globalY(), 
			s_instance->rects[1].width(),
			s_instance->rects[1].height() );

		s_instance->gameListBox.setTopSkip( 3 );

		s_instance->gameListBox.setOrange(true);

		for ( int i = 0; i < s_instance->buttonCount; i++ )
			s_instance->buttons[i].setMessageOnRelease();

		s_instance->templateItem.init( &file, "AnimText" );
		s_instance->templateItem.resize( s_instance->gameListBox.width() - 30, s_instance->templateItem.height() );

		for ( int i = 0; i < s_instance->editCount; ++i )
		{
			s_instance->edits[i].allowWierdChars( 0 );
		}

	}

	s_instance->getButton( YES )->setPressFX( LOG_NEXTBACKBUTTONS );
	return 0;		
}

void LogisticsSaveDialog::begin()
{
	g_filePick.arm();
	g_exportPick.arm();
	beginFadeIn( 0 ); // turn off any fades...
	if ( hasDefsEditBox() )
		requestDefsEditFocus( kSvEditKey );
	else
		edits[0].setFocus(true);
	initDialog(savePath, 0);
	targetPath.clear();
	confirmed = false;
	status = RUNNING;
	bPromptOverwrite = 0;
	bDeletePrompt = 0;
	bLoad = 0;
	bCampaign = 0;
	externalPath.clear();
	loadFileError.clear();

	// need to change all the texts
	textObjects[0].setText( IDS_DIALOG_SAVE_GAME );
	textObjects[1].setText( IDS_DIALOG_GAME_LIST );
	setDefsElementText( kSvListKey, "GAME LIST" );
	setDefsElementText( kSvInfoKey, "" );
	setDefsElementText( kSvTitleKey, "SAVE GAME" );

	buttons[2].setText( IDS_DIALOG_SAVE );
	setDefsElementText( kSvActionBtnKey, "SAVE" );

	if ( hasDefsEditBox() )
		setDefsEditText( kSvEditKey, "" );
	else
	{
		edits[0].setEntry( "" );
		edits[0].limitEntry( 20 );
	}

	setDefsElementTextureNode( kSvMapKey, 0 );
	statics[MAP_STATIC].setTexture( static_cast<unsigned long>(0) );

	aListItem* pItem = gameListBox.GetItem( 0 );
	if ( pItem )
	{
		pItem->select();
		const char* itemText = (static_cast<aTextListItem*>(pItem))->getText();
		if ( hasDefsEditBox() )
			setDefsEditText( kSvEditKey, itemText ? itemText : "" );
		else
			edits[0].setEntry( itemText );
		selectedName = mc2::str::from_c( ( (static_cast<aLocalizedListItem*>(pItem))->getHiddenText() ) );
	}

	updateMissionInfo();




	LogisticsDialog::begin();

}


void LogisticsSaveDialog::beginLoad(bool bSkipSaveScan)
{
	g_filePick.arm();
	g_exportPick.arm();
	beginFadeIn( 0 );
	// Don't focus the filename on open -- an active ImGui InputText keeps
	// its own buffer (ignoring external setEditText) and renders below the page's
	// foreground rects. The EditBox pass draws the value in the foreground when
	// the box is not actively being edited.
	if ( !hasDefsEditBox() )
		edits[0].setFocus(true);
	status = RUNNING;
	bPromptOverwrite = 0;
	bDeletePrompt = 0;
	bLoad = 1;
	bCampaign = 0;
	externalPath.clear();
	loadFileError.clear();

	// need to change all the texts...
	textObjects[0].setText( IDS_DIALOG_LOAD_GAME );
	textObjects[1].setText( IDS_DIALOG_GAME_LIST );
	setDefsElementText( kSvListKey, "GAME LIST" );
	setDefsElementText( kSvInfoKey, "" );
	setDefsElementText( kSvTitleKey, "LOAD GAME" );

	buttons[2].setText( IDS_LOAD );
	setDefsElementText( kSvActionBtnKey, "LOAD" );

	if ( hasDefsEditBox() )
		setDefsEditText( kSvEditKey, "" );
	else
	{
		edits[0].setEntry( "" );
		edits[0].limitEntry( 20 );
	}

	if (!bSkipSaveScan)
	{
		// Scan save directory and update UI — skip when called from beginCampaign()
		// since initDialog(campaignPath, 1) immediately overwrites the list.
		initDialog(savePath, 0);

		aListItem* pItem = gameListBox.GetItem( 0 );
		if ( pItem )
		{
			pItem->select();
			const char* itemText = (static_cast<aTextListItem*>(pItem))->getText();
			if ( hasDefsEditBox() )
				setDefsEditText( kSvEditKey, itemText ? itemText : "" );
			else
				edits[0].setEntry( itemText );
			selectedName = mc2::str::from_c( ( (static_cast<aLocalizedListItem*>(pItem))->getHiddenText() ) );
		}

		updateMissionInfo();
	}

	LogisticsDialog::begin();

}

void LogisticsSaveDialog::choose( bool load, const std::string& name )
{
	if ( !load ) { begin(); requestSave( name ); return; }
	beginLoad( true );
	saveLeaves = mc2::saveLeaves( mc2::platform::GlobLooseFiles( savePath, "*" ) );
	selectedName = name;
	status = YES;
	end();
}

void LogisticsSaveDialog::beginCampaign()
{
	beginLoad(true); // skip save-game scan — overwritten by initDialog(campaignPath, 1) below
	textObjects[0].setText( "CHOOSE A CAMPAIGN" );
	setDefsElementText( kSvTitleKey, "CHOOSE A CAMPAIGN" );
	textObjects[1].setText( "CAMPAIGN LIST" );
	setDefsElementText( kSvListKey, "CAMPAIGN LIST" );
	buttons[2].setText( IDS_NEXT );
	setDefsElementText( kSvActionBtnKey, "NEXT" );
	edits[0].limitEntry( 20 );
	bCampaign= true;
	initDialog(campaignPath, 1);
	if ( !gameListBox.GetItemCount() )
	{
		selectedName = "campaign";
		bDone = true;
		return;
	}
	else
	{
		aListItem* pItem = gameListBox.GetItem( 0 );
		if ( pItem )
		{
			gameListBox.SelectItem( 0 );
			const char* text = (static_cast<aTextListItem*>(pItem))->getText();
			if ( hasDefsEditBox() )
				setDefsEditText( kSvEditKey, text ? text : "" );
			else
				edits[0].setEntry( text );
			selectedName = mc2::str::from_c( ( (static_cast<aLocalizedListItem*>(pItem))->getHiddenText() ) );
		}
	}

	updateMissionInfo();
}


void LogisticsSaveDialog::rebuildCampaignList()
{
    gameListBox.removeAllItems(true);
    const auto add = [&](std::string_view key, std::string_view label) {
        auto item = std::make_unique<aLocalizedListItem>();
        *item = templateItem;
        item->setText(label);
        const std::string keyText(key);
        item->setHiddenText(keyText.c_str());
        item->setColor(edits[0].getColor());
        gameListBox.AddItem(item.release());
    };
    // Stock and standalone campaigns, then one header per family whose campaigns it shows while open (the mech bay list's
    // source headers, MechPurchaseScreen::renderPurchaseGroups), all rows in the list's own font and colour.
    for (const auto& row : PlayerFrontEnd::campaignListRows(campaignEntries, openCampaignGroups)) add(row.key, row.text);
    // Keep the selected campaign; a row whose group just closed falls back to the first row.
    long select = 0;
    for (long i = 0; i < gameListBox.GetItemCount(); i++)
        if (selectedName == static_cast<aLocalizedListItem*>(gameListBox.GetItem(i))->getHiddenText()) { select = i; break; }
    gameListBox.SelectItem(select);
    setDefsListSelection("game.mcl_sm.list.game_list", static_cast<int>(select));
    if (auto* item = static_cast<aLocalizedListItem*>(gameListBox.GetItem(select))) {
        selectedName = item->getHiddenText();
        setDefsEditText(kSvEditKey, item->getText());
        edits[0].setEntry(item->getText());
    }
    updateMissionInfo();
}

bool LogisticsSaveDialog::toggleClickedGroup( long row )
{
	if ( row < 0 || row >= gameListBox.GetItemCount() )
		return false;
	const std::string_view key = static_cast<aLocalizedListItem*>( gameListBox.GetItem( row ) )->getHiddenText();
    if (!key.starts_with(PlayerFrontEnd::kGroupRow)) return false;
    const std::string group(key.substr(PlayerFrontEnd::kGroupRow.size()));
    if (std::erase(openCampaignGroups, group) == 0) openCampaignGroups.push_back(group);
    rebuildCampaignList();
    return true;
}

std::string LogisticsSaveDialog::savePathFor( const std::string& name ) const
{
	return std::string( savePath ) + mc2::saveLeaf( saveLeaves, name );
}

void LogisticsSaveDialog::initDialog( mc2::czstring path, bool bCampaign )
{
	gameListBox.removeAllItems( true );
	campaignEntries = PlayerFrontEnd::otherModCampaigns();
	if (bCampaign) { openCampaignGroups.clear(); rebuildCampaignList(); return; }

	saveLeaves = mc2::saveLeaves( mc2::platform::GlobLooseFiles( path, "*" ) );
	for ( const auto& leaf : saveLeaves )
	{
		const std::string full = std::string( path ) + leaf;
		if ( leaf.size() <= 4 || !mc2::platform::IsLooseFile( full.c_str() ) || !isCorrectVersionCampaignSave( full ) )
			continue;
		const std::string stem = leaf.substr( 0, leaf.size() - 4 );
		if ( mc2::saveLeaf( saveLeaves, stem ) != leaf ) continue;
		auto entry = std::make_unique<aLocalizedListItem>();
		*entry = s_instance->templateItem;
		entry->setText( stem.c_str() );
		entry->setHiddenText( stem.c_str() );
		entry->setColor( edits[0].getColor() );
		gameListBox.AddItem( std::move( entry ) );
	}
}

// Scans FIT text for [Version] VersionNumber the way FitIniFile's seekBlock and
// readIdLong do, without building the block index.
static bool scanSaveVersion( std::string_view text, long& versionNumber )
{
	bool inVersionBlock = false;
	const char* cursor = text.data();
	const char* end = text.data() + text.size();
	while ( cursor < end )
	{
		const char* lineEnd = cursor;
		while ( lineEnd < end && *lineEnd != '\r' && *lineEnd != '\n' )
			++lineEnd;

		if ( lineEnd > cursor && cursor[0] == '[' )
		{
			// seekBlock compares the whole id; ids are case-sensitive.
			const char* close = std::find( cursor, lineEnd, ']' );
			inVersionBlock = ( close != lineEnd && std::string_view( cursor + 1, close - cursor - 1 ) == "Version" );
		}
		else if ( inVersionBlock )
		{
			// Same match as FitIniFile::readIdLong: "l <name>" case-insensitive, then '='.
			constexpr size_t prefixLength = 15; // "l VersionNumber"
			if ( static_cast<size_t>( lineEnd - cursor ) >= prefixLength
				&& S_strnicmp( cursor, "l VersionNumber", prefixLength ) == 0 )
			{
				const char* value = cursor + prefixLength;
				while ( value < lineEnd && isspace( static_cast<unsigned char>( *value ) ) )
					++value;
				if ( value < lineEnd && *value == '=' )
				{
					versionNumber = atol( std::string( value + 1, lineEnd ).c_str() );
					return true;
				}
			}
		}

		cursor = lineEnd;
		if ( cursor < end && *cursor == '\r' )
			++cursor;
		if ( cursor < end && *cursor == '\n' )
			++cursor;
	}

	return false;
}

// Reads just [Version] VersionNumber from the head of a save. FitIniFile::open
// parses and indexes every block, which made the load dialog scan the whole save
// directory (256 saves x ~150 KB) on open. Only saves whose Version block is
// outside the window pay for a full-file read.
static bool quickReadSaveVersion( const std::filesystem::path& filePath, long& versionNumber )
{
	constexpr size_t kWindow = 64 * 1024;
	char buffer[kWindow];

	std::ifstream in( mc2::platform::StreamPath(filePath), std::ios::binary );	// path-audit: loose-only
	if ( !in )
		return false;

	in.read( buffer, static_cast<std::streamsize>( kWindow ) );
	size_t length = static_cast<size_t>( in.gcount() );
	if ( length < 6 || memcmp( buffer, "FITini", 6 ) != 0 )
		return false;

	// A full window can end mid-line; drop that fragment so a truncated
	// VersionNumber is never accepted. The full-file rescan below sees it whole.
	if ( length == kWindow )
	{
		while ( length > 0 && buffer[length - 1] != '\r' && buffer[length - 1] != '\n' )
			--length;
	}

	if ( scanSaveVersion( std::string_view( buffer, length ), versionNumber ) )
		return true;

	// Old saves can put Version after an arbitrarily large variant section.
	// Rescan from the start: the window tail dropped above must not be lost,
	// but never read a corrupt/huge save whole: cap the rescan at 4 MB.
	constexpr size_t kRescanMax = 4 * 1024 * 1024;
	in.clear();
	in.seekg( 0, std::ios::beg );
	std::vector<char> whole( kRescanMax );
	in.read( whole.data(), static_cast<std::streamsize>( kRescanMax ) );
	whole.resize( static_cast<size_t>( in.gcount() ) );
	return scanSaveVersion( std::string_view( whole.data(), whole.size() ), versionNumber );
}

bool isCorrectVersionCampaignSave(std::string_view path)
{
	long version = 0;
	return quickReadSaveVersion(std::filesystem::u8path(path), version) && mc2::logistics_save::saveVersionReadable(version);
}

bool validateSaveFileForLoad(std::string_view path)
{
	if ( !isCorrectVersionCampaignSave( path ) )
		return false;
	FitIniFile file;
	if ( NO_ERR != file.open( std::string( path ).c_str(), READ, 50, true ) )
		return false;
	return mc2::logistics_save::completeSave( file );
}

namespace {
// "Load from file": the native open dialog (SDL3, so Linux gets its own) answers on its own thread; update() picks the answer up.
std::filesystem::path lastLoadDirFile()
{
	// Next to the save folder, in the per-user data dir (not options.cfg).
	const auto saves = std::filesystem::path( savePath ).lexically_normal();
	return ( saves.has_filename() ? saves.parent_path() : saves.parent_path().parent_path() ) / "load_from_file_dir.txt";
}

void onFilePicked( const char* path )
{
	g_filePick.finish( path );
}

void onExportPicked( const char* path )
{
	g_exportPick.finish( path );
}

std::string lastLoadDir()
{
	std::string startDir;
	if ( const auto file = lastLoadDirFile(); !file.empty() )
	{
		std::ifstream in( file );	// path-audit: loose-only
		std::getline( in, startDir );
	}
	return startDir;
}

void openFilePicker()
{
	if ( !g_filePick.start() )
		return;
	const std::string startDir = lastLoadDir();
	mc2::platform::PickSaveFile( startDir.empty() ? nullptr : startDir.c_str(), onFilePicked );
}

std::string pathUtf8(const std::filesystem::path& path)
{
    const auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

void rememberLoadDir( const std::filesystem::path& chosen )
{
	const auto file = lastLoadDirFile();
	if ( file.empty() )
		return;
	std::ofstream out( file, std::ios::trunc );	// path-audit: loose-only
	out << pathUtf8(chosen.parent_path()) << '\n';
}
}

// The Load menu's button row has a gap between CANCEL and LOAD: the button sits there, drawn like the other
// buttons (red text, white on hover) in the page's own scale.
std::optional<LogisticsSaveDialog::ButtonRect> LogisticsSaveDialog::loadFileButtonRect( int which )
{
	float cx, cy, cw, ch, sx, sy, sw, sh;
	if ( !getDefsElementScreenRect( "game.mcl_sm.button.cancel_button", cx, cy, cw, ch ) ||
		!getDefsElementScreenRect( "game.mcl_sm.button.save_button_this_should_say_load_for_load_mission_dialog", sx, sy, sw, sh ) )
		return std::nullopt;
	// Two equal rows inside the button strip, clear of the dialog frame above and below.
	const float gap = ch * 0.08f;
	const float margin = ch * 0.1f;
	const float rowH = ( ch - 2 * margin - gap ) * 0.5f;
	const ButtonRect rect{ cx + cw + gap, cy + margin, sx - gap - ( cx + cw + gap ), rowH };
	if ( rect.w <= 0 )
		return std::nullopt;
	if ( which == 0 )
		return rect;
	// Second line, same height, split in two.
	const float half = ( rect.w - gap ) * 0.5f;
	const float y2 = rect.y + rect.h + gap;
	return which == 1 ? ButtonRect{ rect.x, y2, half, rect.h } : ButtonRect{ rect.x + half + gap, y2, half, rect.h };
}

static bool mouseInRect( const auto& r )
{
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	return mouse.x >= r.x && mouse.x <= r.x + r.w && mouse.y >= r.y && mouse.y <= r.y + r.h;
}

// One of the three buttons: dark plate, red text (white on hover), dimmed when it cannot act.
static void drawFileButton( ImDrawList* draw, const auto& r, const char* label, bool enabled )
{
	const bool hot = enabled && mouseInRect( r );
	const ImU32 ink = !enabled ? IM_COL32( 198, 102, 0, 90 ) : hot ? IM_COL32( 255, 255, 255, 255 ) : IM_COL32( 198, 102, 0, 255 );
	draw->AddRectFilled( ImVec2( r.x, r.y ), ImVec2( r.x + r.w, r.y + r.h ), IM_COL32( 0, 0, 0, 150 ) );
	draw->AddRect( ImVec2( r.x, r.y ), ImVec2( r.x + r.w, r.y + r.h ), ink );
	const float size = r.h * 0.55f;
	const ImVec2 text = ImGui::GetFont()->CalcTextSizeA( size, FLT_MAX, 0.f, label );
	draw->AddText( ImGui::GetFont(), size, ImVec2( r.x + ( r.w - text.x ) * 0.5f, r.y + ( r.h - text.y ) * 0.5f ), ink, label );
}

void LogisticsSaveDialog::clickSavesFolder()
{
	const std::filesystem::path dir( std::filesystem::u8path( savePath ) );
	std::error_code ec;
	if ( !std::filesystem::exists( dir, ec ) )
		mc2::platform::CreateSaveDirectory( savePath );
	const auto absolute = std::filesystem::absolute( dir, ec );
	mc2::platform::OpenFolder( ( ec ? dir : absolute ).wstring().c_str() );
	mc2::fmt::print_err( "[SAVES_FOLDER v1] opened={}\n", pathUtf8( ec ? dir : absolute ) );
}

void LogisticsSaveDialog::clickExport()
{
	if ( selectedName.empty() || !g_exportPick.start() )
		return;
	exportSource = savePathFor( selectedName );
	const std::string startDir = lastLoadDir();
	const std::string leaf = pathUtf8( std::filesystem::u8path( exportSource ).filename() );
	mc2::fmt::print_err( "[EXPORT v1] dialog source={}\n", exportSource );
	mc2::platform::PickSaveTarget( startDir.empty() ? nullptr : startDir.c_str(), leaf.c_str(), onExportPicked );
}

void LogisticsSaveDialog::updateLoadFromFile()
{
	if ( !bLoad || bCampaign || bPromptOverwrite || bDeletePrompt || !enterAnim.isDone() || exitAnim.isAnimating() )
		return;
	if ( ImGui::GetCurrentContext() && ImGui::IsMouseReleased( 0 ) )
		for ( int which = 0; which < 3; ++which )
			if ( const auto rect = loadFileButtonRect( which ); rect && mouseInRect( *rect ) )
			{
				loadFileError.clear();
				loadFileNoticeOk = false;
				if ( which == 0 ) openFilePicker();
				else if ( which == 1 ) clickSavesFolder();
				else clickExport();
			}
	if ( const auto target = g_exportPick.take() )
	{
		const auto dest = mc2::exportTargetFor( std::filesystem::u8path( *target ) );
		const std::string why = dest.empty() ? "A file of that name with .fit exists; pick it in the dialog to replace it"
			: mc2::exportSaveCopy( std::filesystem::u8path( exportSource ), dest );
		mc2::fmt::print_err( "[EXPORT v1] target={} result={}\n", *target, why.empty() ? "ok" : why );
		loadFileNoticeOk = why.empty();
		loadFileError = why.empty() ? "Exported to " + pathUtf8( dest ) : "Export failed: " + why;
	}
	const auto picked = g_filePick.take();
	if ( !picked )
		return;
	const std::string& chosen = *picked;
	const auto native = std::filesystem::u8path(chosen);
	rememberLoadDir( native );
	if ( !validateSaveFileForLoad( chosen ) )
	{
		loadFileNoticeOk = false;
		loadFileError = "Not a loadable MechCommander 2 save: " + pathUtf8(native.filename());
		return;
	}
	loadFileError.clear();
	externalPath = chosen;
	selectedName = pathUtf8(native.stem());
	status = YES;
	beginFadeOut( 1.0 );
	end();
}

void LogisticsSaveDialog::renderLoadFromFile()
{
	if ( !bLoad || bCampaign || !ImGui::GetCurrentContext() || !enterAnim.isDone() || exitAnim.isAnimating() )
		return;
	const auto rect = loadFileButtonRect();
	if ( !rect )
		return;
	const auto [x, y, w, h] = *rect;
	{ static bool once = false; if ( !once ) { once = true; const auto b = *loadFileButtonRect( 1 ); const auto c = *loadFileButtonRect( 2 ); mc2::fmt::print_err( "TMPRECT win={},{} r0={},{},{},{} r1={},{},{},{} r2={},{},{},{}\n", x - w * 0.2f, y, x, y, w, h, b.x, b.y, b.w, b.h, c.x, c.y, c.w, c.h ); } }
	// A window like the author line's: the engine's UI pass submits windows, not the viewport foreground list.
	ImGui::SetNextWindowPos( ImVec2( x - w * 0.2f, y ) );
	ImGui::SetNextWindowSize( ImVec2( w * 1.4f, h * 4.4f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0, 0 ) );
	ImGui::Begin( "##load_from_file", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs );
	ImDrawList* draw = ImGui::GetWindowDrawList();
	drawFileButton( draw, *rect, "LOAD FROM FILE", true );
	if ( const auto folder = loadFileButtonRect( 1 ) )
		drawFileButton( draw, *folder, "SAVES FOLDER", true );
	if ( const auto exportRect = loadFileButtonRect( 2 ) )
		drawFileButton( draw, *exportRect, "EXPORT", !selectedName.empty() );
	if ( !loadFileError.empty() )
		draw->AddText( ImGui::GetFont(), h * 0.42f, ImVec2( x - w * 0.15f, y + h * 2.2f ), loadFileNoticeOk ? IM_COL32( 120, 255, 120, 255 ) : IM_COL32( 255, 80, 60, 255 ), loadFileError.c_str(), nullptr, w * 1.3f );
	ImGui::End();
	ImGui::PopStyleVar();
}

void LogisticsSaveDialog::readCampaignNameFromFile( mc2::czstring fileName, std::span<char> resultName )
{
	FullPathFileName path;
	path.init( campaignPath, fileName, ".fit" );

	FitIniFile file;

	if ( NO_ERR != file.open( const_cast<char*>(static_cast<const char*>(path)) ) )
	{
		char errorStr[256];
		(*std::format_to_n( errorStr, sizeof(errorStr) - 1, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)) ).out = '\0');
		Assert( 0, 0, errorStr );
	}

	
	long result = file.seekBlock( "Campaign" );
	Assert( result == NO_ERR, 0, "Coudln't find the mission settings block in the mission file" );

	resultName[0] = 0;
	long lName = 0;

	result = file.readIdLong( "NameID", lName );
	if ( result == NO_ERR )
	{
		cLoadString( lName, resultName.data(), static_cast<long>(resultName.size()) );
	}
	else
	{
		result = file.readIdString( "CampaignName", resultName.data(), static_cast<long>(resultName.size()) );
		Assert( result == NO_ERR, 0, "couldn't find the missionName" );
	}
}

void LogisticsSaveDialog::end()
{
	g_filePick.disarm();
	g_exportPick.disarm();
	setDefsElementTextureNode( kSvMapKey, 0 );
	statics[MAP_STATIC].setTexture( static_cast<unsigned long>(0) );
	bCampaign = 0;
	LogisticsDialog::end();

}
void LogisticsSaveDialog::update()
{
	updateLoadFromFile();
	if ( !bPromptOverwrite && !bDeletePrompt )
		LogisticsDialog::update();

	if ( exitAnim.isDone() )
		bDone = true;

	buttons[2].disable( 0 );
	buttons[0].disable( 0 );
	const bool noSaves = bLoad && !bCampaign && !gameListBox.GetItemCount();
	if ( aButton* deleteButton = getButton( DELETE_BUTTON ) )
	{
		deleteButton->hide( bCampaign );
		if ( !bCampaign )
			deleteButton->disable( noSaves );
	}
	setDefsElementVisible( "game.mcl_sm.button.delete_button", !bCampaign );
	setDefsElementDisabled( "game.mcl_sm.button.delete_button", noSaves );

	std::string fileName;
	if ( hasDefsEditBox() )
	{
		std::string s;
		getDefsEditText( kSvEditKey, s );
		fileName = s.c_str();
	}
	else
		fileName = edits[0].entry();

	if (bCampaign)
	{
		fileName.clear();
		std::string displayName;
		if ( hasDefsEditBox() )
		{
			std::string s;
			getDefsEditText( kSvEditKey, s );
			displayName = s.c_str();
		}
		else
			displayName = edits[0].entry();
		{
			/*if there is a selected item and it matches the text in the editbox, then use that selected item*/
			aLocalizedListItem* pSelectedItem = nullptr;
			int selectedIndex = gameListBox.GetSelectedItem();
			if ((0 <= selectedIndex) && (gameListBox.GetItemCount() > selectedIndex))
			{
				pSelectedItem = dynamic_cast<aLocalizedListItem*>(gameListBox.GetItem(selectedIndex));
			}
			if (pSelectedItem)
			{
				if ( mc2::str::iequals( displayName, mc2::str::from_c( pSelectedItem->getText() ) ) )
				{
					fileName = mc2::str::from_c( pSelectedItem->getHiddenText() );
				}
			}
		}

		if (fileName.empty())
		{
			/* No item is selected or the selected item doesn't match the editbox. */
			// loop through the entries in the game list box, and fine the same one, and find its hidden text
			for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
			{
				aLocalizedListItem* pItem = dynamic_cast<aLocalizedListItem*>(gameListBox.GetItem( i ));
				if ( mc2::str::iequals( displayName, mc2::str::from_c( pItem->getText() ) ) )
				{
					fileName = mc2::str::from_c( pItem->getHiddenText( ) );
					break;
				}
			}
		}
	}

	if ( bCampaign && PlayerFrontEnd::isCrossModKey( fileName ) )
	{
		// A campaign of another mod layer: there is no FIT in the mounted files, the start mounts it first.
		getButton( YES )->disable( false );
	}
	else if ( bLoad && !bCampaign && !fileName.empty() )
	{
		// Only the scanned list contains compatible saves. A typed path cannot bypass it.
		if ( status == RUNNING && !bDeletePrompt && fileName != selectedName )
		{
			for ( int i = 0; i < gameListBox.GetItemCount(); ++i )
			{
				auto* item = static_cast<aLocalizedListItem*>(gameListBox.GetItem(i));
				if ( fileName != item->getHiddenText() ) continue;
				selectedName = fileName;
				gameListBox.SelectItem( i );
				setDefsListSelection( "game.mcl_sm.list.game_list", i );
				updateMissionInfo();
				break;
			}
		}
		getButton( YES )->disable( fileName != selectedName || !mc2::platform::IsLooseFile( savePathFor( selectedName ).c_str() ) );
	}
	else if ( bCampaign && !fileName.empty() )
	{
		FullPathFileName path;
		bool do_not_lower = true;
		path.init( campaignPath, fileName.c_str(), ".fit" , do_not_lower);

		if ( fileExists( path ) )
			getButton( YES )->disable( false );
		else
			getButton( YES )->disable( true );
	}
	else if (fileName.empty() )
	{	
		getButton( YES )->disable( true );	
	}
	else
		getButton( YES )->disable( false );


	if ( bPromptOverwrite )
	{
		LogisticsOKDialog::instance()->update();
		if ( LogisticsOKDialog::instance()->isDone() )
		{
			if ( YES == LogisticsOKDialog::instance()->getStatus() )
			{
				status = YES;
				confirmed = true;
				bPromptOverwrite = 0;
				end();
			}
			else if ( NO == LogisticsOKDialog::instance()->getStatus() )
			{
				bPromptOverwrite = 0;
			}
		}
	}
	else if ( bDeletePrompt )
	{
		LogisticsOKDialog::instance()->update();
		if ( YES == LogisticsOKDialog::instance()->getStatus() )
		{
			const std::string name = bCampaign ? std::string( campaignPath ) + deleteTargetName + ".fit" : savePathFor( deleteTargetName );
			if ( !deleteTargetName.empty() )
			{
				// delete the file
				mc2::platform::RemovePath( name.c_str() );
			}
			deleteTargetName.clear();

				initDialog(bCampaign ? campaignPath : savePath, bCampaign ? 1 : 0 );
				bDeletePrompt = 0;

				if ( hasDefsEditBox() )
				{
					std::string s;
					getDefsEditText( kSvEditKey, s );
					selectedName = s.c_str();
					setDefsEditText( kSvEditKey, "" );
				}
				else
				{
					selectedName = edits[0].entry();
					edits[0].setEntry( "" );
				}
				selectedName = "";

				aListItem* pItem = gameListBox.GetItem( 0 );
				if ( pItem )
				{
					gameListBox.SelectItem( 0 );
					const char* itemText = (static_cast<aTextListItem*>(pItem))->getText();
					if ( hasDefsEditBox() )
						setDefsEditText( kSvEditKey, itemText ? itemText : "" );
					else
						edits[0].setEntry( itemText );
					selectedName = mc2::str::from_c( ( (static_cast<aLocalizedListItem*>(pItem))->getHiddenText() ) );
				}
				updateMissionInfo();

		}
		else if ( NO == LogisticsOKDialog::instance()->getStatus() )
		{
			bDeletePrompt = 0;
			deleteTargetName.clear();
		}
	
	}
	
	const bool defsList = getDefsListItemCount( "game.mcl_sm.list.game_list" ) > 0;
	if ( !defsList )
		gameListBox.update();

	if ( hasDefsUiPage() )
	{
		// Try to sync list selection from the v2 page (requires a GuiList element).
		// mcl_sm.fit currently has no GuiList, so defsItem == -1 and we fall
		// through to the legacy click block below.
		const int defsItem = getDefsListSelection( "game.mcl_sm.list.game_list" );
		// A group header row toggles its campaigns instead of becoming the selection.
		const bool groupToggled = defsItem != gameListBox.GetSelectedItem() && toggleClickedGroup( defsItem );
		if ( !groupToggled && defsItem >= 0 && defsItem < gameListBox.GetItemCount() &&
			 defsItem != gameListBox.GetSelectedItem() )
		{
			gameListBox.SelectItem( defsItem );
			for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
				gameListBox.GetItem( i )->setColor( edits[0].getColor() );
			gameListBox.GetItem( defsItem )->setColor( edits[0].getHighlightColor() );
			const char* text = (static_cast<aTextListItem*>(gameListBox.GetItem( defsItem )))->getText();
			if ( hasDefsEditBox() )
				setDefsEditText( kSvEditKey, text ? text : "" );
			else
				edits[0].setEntry( text );
			selectedName = mc2::str::from_c( (static_cast<aLocalizedListItem*>(gameListBox.GetItem( defsItem )))->getHiddenText() );
			updateMissionInfo();
		}
		else if ( !defsList && userInput->isLeftClick() )
		{
			// No v2 list present — use legacy list-click path for item selection.
			// Buttons are already handled by defsUiPage->update(), so there's no
			// conflict with the v2 button routing.
			if ( gameListBox.pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
			{
				int item = gameListBox.GetSelectedItem();
				if ( item != -1 && !toggleClickedGroup( item ) )
				{
					for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
						gameListBox.GetItem( i )->setColor( edits[0].getColor() );
					gameListBox.GetItem( item )->setColor( edits[0].getHighlightColor() );
					const char* text = (static_cast<aTextListItem*>(gameListBox.GetItem( item )))->getText();
					if ( hasDefsEditBox() )
						setDefsEditText( kSvEditKey, text ? text : "" );
					else
						edits[0].setEntry( text );
					selectedName = mc2::str::from_c( (static_cast<aLocalizedListItem*>(gameListBox.GetItem( item )))->getHiddenText() );
					updateMissionInfo();
				}
			}
		}
	}
	else if ( userInput->isLeftClick()  )
	{
		if ( gameListBox.pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
		{
			// get selected item
			int item = gameListBox.GetSelectedItem();
			if ( item != -1 && !toggleClickedGroup( item ) )
			{
				for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
				{
					gameListBox.GetItem( i )->setColor( edits[0].getColor() );
				}
				gameListBox.GetItem( item )->setColor( edits[0].getHighlightColor() );
				const char* text = (static_cast<aTextListItem*>(gameListBox.GetItem( item )))->getText();
				edits[0].setEntry( text );
				selectedName = mc2::str::from_c( (static_cast<aLocalizedListItem*>(gameListBox.GetItem( item )))->getHiddenText() );

				// update mission info
				updateMissionInfo();
			}
		}
		else if ( edits[0].pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
		{
			gameListBox.SelectItem( -1 );
			for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
			{
				gameListBox.GetItem( i )->setColor( edits[0].getColor() );
			}
		}
	}

}

void LogisticsSaveDialog::updateCampaignMissionInfo()
{
	// A row for a campaign in another mod folder ("<mod>::<fit>"): its FIT and mission art are not in the mounted files.
	// The stock row of a mod session ("::campaign") has no mod folder: the mounted files hold the base FIT (kept under kStockCampaignKey when a mod shadows campaign.fit).
	std::string campaignFit = selectedName;
	if ( selectedName == PlayerFrontEnd::kStockNoModKey || selectedName == "::tutorial" )
	{
		campaignFit = selectedName == "::tutorial" ? "tutorial" : "campaign";
		if ( campaignFit == "campaign" && mc2::vfs::lookup( mc2::vfs::kStockCampaignKey ) )
		{
			campaignFit = std::string( mc2::vfs::kStockCampaignKey.substr( mc2::vfs::kStockCampaignKey.rfind( '/' ) + 1 ) );
			campaignFit.resize( campaignFit.size() - 4 );
		}
	}
	else if ( selectedName.find( "::" ) != std::string::npos )
	{
		if ( const auto plan = mc2::campaign_preview::plan( "mods", selectedName ) )
			setMission( plan->mission.c_str(), &*plan );
		else
			setMission( "" );
		return;
	}

	FitIniFile file;
	FullPathFileName path;
	path.init( campaignPath, campaignFit.c_str(), ".fit" );
	if ( NO_ERR != file.open( path ) )
	{
		Assert( 0, 0, "coudln't find the campaign file\n" );
	}

	char fileName[256];

	if ( NO_ERR == file.seekBlock( "Group0Mission0" ) )
	{
		if ( NO_ERR != file.readIdString( "FileName", fileName, sizeof(fileName) - 1 ) )
		{				
			setMission( "" );
		}		
		else
		{
			setMission( fileName );
		}
	}	
	else
		setMission( "" );

}
void LogisticsSaveDialog::updateMissionInfo()
{
    std::string mod;
    if (bCampaign) mod = selectedName.substr(0, selectedName.find("::"));
    else if (!selectedName.empty()) {
        const std::string path = savePathFor( selectedName );
        FitIniFile save;
        char recorded[256] = {};
        const bool hasActiveMod = save.open(path.c_str(), READ, 50, true) == NO_ERR && save.seekBlock("General") == NO_ERR &&
            save.readIdString("ActiveMod", recorded, 255) == NO_ERR;
        mod = std::string(mc2::saveLabelMod(recorded, hasActiveMod, PlayerFrontEnd::activeModId()));
    }
    campaignAuthor = mod.empty() ? "Microsoft / FASA Interactive" : "Unknown (credits not supplied)";
    std::string saveGroup;
    if (!mod.empty())
        for (const auto& entry : campaignEntries)
            if (entry.key.starts_with(mod + "::")) { campaignAuthor = entry.author; saveGroup = entry.group; break; }
    const bool resourcePointsLabel = mc2::saveShowsResourcePoints(saveGroup, mod);

	if ( selectedName.empty() )
	{
		setDefsElementText( kSvInfoKey, "" );
		textObjects[2].setText( "" );
		setDefsElementTextureNode( kSvMapKey, 0 );
		statics[MAP_STATIC].setColor( 0 );
		return;
	}

	if ( bCampaign )
	{
		updateCampaignMissionInfo();
		return;
	}


	const std::string fileName = savePathFor( selectedName );

	FitIniFile file;
	if ( NO_ERR == file.open( fileName.c_str(), READ, 50, true ) )
	{
		char tmp[256];
		char tmp2[256];
		char real[1024];
		file.seekBlock( "General" );

		tmp[0] = 0;
		file.readIdString( "CampaignName", tmp, 255);
		_splitpath( tmp, nullptr, nullptr, tmp2, nullptr );
		strcpy( real, tmp2 );
		strcat( real, "\n" );

		if ( NO_ERR == file.readIdString( "MissionName", tmp, 255 ) )
		{
			strcat( real, tmp );
			strcat( real, "\n" );
		}

		if ( NO_ERR == file.readIdString( "MissionFileName", tmp, 255 ) )
		{
			mc2::campaign_preview::Plan plan;
			if ( !mod.empty() && mod != PlayerFrontEnd::activeModId() )
				plan = mc2::campaign_preview::missionPlan( "mods", mod, tmp );
			long textureHandle = MissionBriefingScreen::getMissionTGA( tmp, true, plan.hasSource() ? &plan : nullptr );

			setDefsElementTextureNode( kSvMapKey, textureHandle );
			statics[MAP_STATIC].setTexture( textureHandle );
			statics[MAP_STATIC].setUVs( 0, 127, 127, 0 );
			statics[MAP_STATIC].setColor( 0xffffffff );
		}
		else
		{
			setDefsElementTextureNode( kSvMapKey, 0 );
			statics[MAP_STATIC].setColor( 0 );
		}


		long cBills = 0;
		file.readIdLong( "CBills", cBills );
		if ( resourcePointsLabel )
		{
			const char* moneyLabel = MC2Strings::GetStockByLegacyId( IDS_RP );
			char moneyLine[256];
			if ( moneyLabel && std::strchr( moneyLabel, '%' ) )
				std::snprintf( moneyLine, sizeof( moneyLine ), moneyLabel, cBills );
			else
				std::snprintf( moneyLine, sizeof( moneyLine ), "RESOURCE POINTS:  %ld", cBills );
			strcat( real, withSeparators( moneyLine, cBills ).c_str() );
		}
		else
			strcat( real, withSeparators( mc2msg::message<IDS_DIALOG_CBILLS>( cBills ), cBills ).c_str() );
		strcat( real, "\n" );

		time_t time = file.getFileMTime();
		struct tm* ptm = localtime(&time);

		std::unique_ptr<char[]> timeStr( gos_GetFormattedTime( ptm->tm_hour, ptm->tm_min, ptm->tm_sec ) );
		std::unique_ptr<char[]> dateStr( gos_GetFormattedDate( 0, ptm->tm_year + 1900, ptm->tm_mon + 1, ptm->tm_mday ) );


		strcat( real, mc2msg::message<IDS_DIALOG_TIME>( dateStr.get(), timeStr.get() ).c_str() );


		setDefsElementText( kSvInfoKey, real );
		textObjects[2].setText( real );
	}
	else
	{
		setDefsElementText( kSvInfoKey, "" );
		textObjects[2].setText( "" );
		setDefsElementTextureNode( kSvMapKey, 0 );
		statics[MAP_STATIC].setColor( 0 );
	}


}

void LogisticsSaveDialog::setMission( mc2::czstring fileName, const mc2::campaign_preview::Plan* plan )
{
	if ( strlen( fileName ) )
	{

		long textureHandle = MissionBriefingScreen::getMissionTGA( fileName, true, plan );

		setDefsElementTextureNode( kSvMapKey, textureHandle );
		statics[MAP_STATIC].setTexture( textureHandle );
		statics[MAP_STATIC].setUVs( 0, 127, 127, 0);
		statics[MAP_STATIC].setColor( 0xffffffff );

		FullPathFileName path;
		FitIniFile file;

		path.init( missionPath, fileName, ".fit" );
		const std::string modFit = plan ? plan->missionFit.generic_string() : std::string();

		if ( NO_ERR == ( modFit.empty() ? file.open( path ) : file.open( modFit.c_str() ) ) )
		{
			char missionName[256];
			missionName[0] = 0;
			bool bRes = 0;

			file.seekBlock( "MissionSettings" );
			file.readIdBoolean( "MissionNameUseResourceString", bRes );
			if ( bRes )
			{
				unsigned long lRes;
				file.readIdULong( "MissionNameResourceStringID", lRes );
				cLoadString( lRes, missionName, 255 );
			}
			else
			{
				file.readIdString( "MissionName", missionName, 255 );
			}

			setDefsElementText( kSvInfoKey, missionName );
			textObjects[2].setText( missionName );

		}
		else
		{
			setDefsElementText( kSvInfoKey, "" );
			textObjects[2].setText( "" );
		}

	}
	else
	{
		setDefsElementTextureNode( kSvMapKey, 0 );
		statics[MAP_STATIC].setColor( 0 );
		setDefsElementText( kSvInfoKey, "" );
		textObjects[2].setText( "" );

	}

}
void LogisticsSaveDialog::render()
{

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

	else if ( exitAnim.isAnimating() && !exitAnim.isDone() && !bLoad )
	{
		float time = exitAnim.getCurrentTime();
		float endTime = exitAnim.getMaxTime();
		if ( endTime )
		{
			color = interpolateColor( 0x7f000000, 0x00000000, time/endTime );
			
			
		}
	}

	if ( fadeOutTime )
		color = 0;

	
	GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
	drawRect( rect, color );


	if ( hasDefsUiPage() )
	{
		// Push current game list state into the defs page before it renders.
		setDefsListKeyboard( "game.mcl_sm.list.game_list", true, true );
		std::vector<std::string> items;
		std::vector<unsigned char> skipped;
		const long count = gameListBox.GetItemCount();
		items.reserve( count > 0 ? static_cast<size_t>(count) : 0 );
		skipped.reserve( count > 0 ? static_cast<size_t>(count) : 0 );
		for ( long i = 0; i < count; i++ )
		{
			aListItem* item = gameListBox.GetItem( i );
			const aTextListItem* textItem = static_cast<const aTextListItem*>( item );
			const char* text = textItem ? textItem->getText() : nullptr;
			items.push_back( text ? text : "" );
			const std::string_view key = static_cast<const aLocalizedListItem*>( item )->getHiddenText();
			skipped.push_back( key.starts_with( PlayerFrontEnd::kGroupRow ) ? 1 : 0 );
		}
		setDefsListSkippedRows( "game.mcl_sm.list.game_list", skipped );
		setDefsListItems( "game.mcl_sm.list.game_list", items );
		setDefsListSelection( "game.mcl_sm.list.game_list", static_cast<int>(gameListBox.GetSelectedItem()) );
	}
	else
	{
		if ( xOffset || yOffset )
		{
			gameListBox.move( xOffset, yOffset );
			gameListBox.render();
			gameListBox.move( -xOffset, -yOffset );
		}
		else
		{
			gameListBox.render();
		}
	}

	LogisticsScreen::render( static_cast<int>(xOffset), static_cast<int>(yOffset) );

	renderLoadFromFile();

    if ((bCampaign || bLoad) && ImGui::GetCurrentContext() && enterAnim.isDone() && !exitAnim.isAnimating()) {
        float x, y, w, h;
        if (getDefsElementScreenRect("game.mcl_sm.button.delete_button", x, y, w, h)) {
            // The screen's own font (Agency, as the defs page), wrapped; the size steps down until every line fits the box.
            const std::string line = ( bLoad && !bCampaign && !gameListBox.GetItemCount() ) ? std::string( "No saved games yet" ) : "Author: " + campaignAuthor;
            const float boxH = 2.8f * h;
            int px = std::max( 8, static_cast<int>( h * 0.5f + 0.5f ) );
            std::vector<std::string> wrapped;
            while ( px > 8 && GuiRuntime::CalcUiTextWrapLines( line.c_str(), w, px, "Agency Regular", wrapped ) && wrapped.size() * px * 1.2f > boxH )
                --px;
            GuiRuntime::DrawUiText( x, y - 3 * h, w, boxH, line.c_str(), 0xffff8500, px, 0, "Agency Regular" );
        }
    }

	if ( bPromptOverwrite || bDeletePrompt )
	{
		LogisticsOKDialog::instance()->render();
	}

}

void LogisticsSaveDialog::requestSave( std::string name )
{
	const std::string leaf = mc2::saveFileName( std::move( name ) );
	if ( leaf.empty() ) return;
	confirmed = false;
	targetPath = savePathFor( leaf.substr( 0, leaf.size() - 4 ) );
	const auto exists = mc2::saveExists( targetPath );
	if ( !exists ) targetPath.clear();
	else if ( *exists )
	{
		const auto prompt = mc2msg::message<IDS_DIALOG_OVERWRITE_PROMPT>( leaf.substr( 0, leaf.size() - 4 ) );
		LogisticsOKDialog::instance()->setText( IDS_DIALOG_QUIT_PROMPT, IDS_DIALOG_NO, IDS_DIALOG_YES );
		LogisticsOKDialog::instance()->setText( prompt.c_str() );
		LogisticsOKDialog::instance()->begin();
		bPromptOverwrite = true;
		return;
	}
	status = YES;
	end();
}

int	LogisticsSaveDialog::handleMessage( unsigned long what, unsigned long who )
{
	
	if ( YES == who )
	{
		std::string str;
		if ( hasDefsEditBox() )
		{
			std::string s;
			getDefsEditText( kSvEditKey, s );
			str = s.c_str();
		}
		else
			str = edits[0].entry();
		if ( !bLoad && !bCampaign )
		{
			requestSave( std::move( str ) );
			return 0;
		}
		if ( !bCampaign && ( selectedName.empty() || str != selectedName ) ) return 0;
		status = YES;
		beginFadeOut( 1.0 );
		end();
	}
	if ( NO == who )
	{
		selectedName = "";
		status = NO;
		end();
	}
	if ( DELETE_BUTTON == who )
	{
		if ( bCampaign )
			return 0;
		if (gameListBox.GetItemCount())
		{
			std::string tmpName;
			if ( hasDefsEditBox() )
			{
				std::string s;
				getDefsEditText( kSvEditKey, s );
				tmpName = s.c_str();
			}
			else
				tmpName = edits[0].entry();
			std::vector<std::string> listed;
			for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
			{
				const char* pFileName = (static_cast<aLocalizedListItem*>(gameListBox.GetItem(i)))->getHiddenText();
				listed.push_back( mc2::str::from_c( pFileName ) );
			}
			// An unresolved name deletes nothing. The prompt and the YES branch share deleteTargetName.
			const std::optional<std::string> resolved = mc2::save_delete::resolve( tmpName, listed );
			if ( !resolved )
				return 0;
			selectedName = *resolved;
			deleteTargetName = *resolved;
			const std::string promptString = mc2msg::message<IDS_DIALOG_DELETE_PROMPT>( deleteTargetName );

			LogisticsOKDialog::instance()->setText( IDS_DIALOG_QUIT_PROMPT,
						IDS_DIALOG_NO, IDS_DIALOG_YES );
			LogisticsOKDialog::instance()->setText( promptString.c_str() );
			LogisticsOKDialog::instance()->begin();
	
			bDeletePrompt = true;
		}
	}

	return 0;
}
		
//-------------------------------------------------------------------------------------------------



//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

LogisticsVariantDialog::LogisticsVariantDialog(  )
: templateItem( IDS_DIALOG_LB_FONT )
{
	// The mech lab makes a new dialog for every logistics session: instance()
	// must follow the live one, never a dialog that was already destroyed.
	s_instance = this;
}

//-------------------------------------------------------------------------------------------------

LogisticsVariantDialog::~LogisticsVariantDialog()
{
	gameListBox.destroy();
	if ( s_instance == this )
		s_instance = nullptr;
}

// The variant name lives in the v2 page edit box when the page has one (the
// legacy aEdit is not drawn by the page), else in the legacy edits[0].
std::string LogisticsVariantDialog::entryText()
{
	std::string s;
	if ( hasDefsEditBox() && getDefsEditText( kSvVariantEditKey, s ) )
	{
		// same rules as the legacy edit (no path/format characters), a typed ".fit" and end blanks dropped, 24 max
		std::vector<std::string> listed;   // a listed design comes back whole, as stored (an older save may hold a name with an end blank)
		for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
			listed.push_back( mc2::str::from_c( static_cast<aTextListItem*>( gameListBox.GetItem( i ) )->getText() ) );
		return mc2::variantName( s, 24, listed );
	}
	return edits[0].entry();
}

void LogisticsVariantDialog::setEntryText( std::string text )
{
	if ( hasDefsEditBox() )
		setDefsEditText( kSvVariantEditKey, text );
	else
		edits[0].setEntry( text );
}

//-------------------------------------------------------------------------------------------------

int LogisticsVariantDialog::init( FitIniFile& file )
{
	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button", "Edit");

		file.seekBlock( "InAnim" );
		enterAnim.init( &file, "" );
		file.seekBlock( "OutAnim" );
		exitAnim.init( &file, "" );

		gameListBox.init( rects[1].globalX(), 
			rects[1].globalY(), 
			rects[1].width(),
			rects[1].height() );

		gameListBox.setOrange(true);

		for ( int i = 0; i < buttonCount; i++ )
			buttons[i].setMessageOnRelease();

	edits[0].limitEntry( 14 );

	templateItem.init( file, "AnimText" );

	for (int i = 0; i < editCount; i++ )
	{
		edits[i].allowWierdChars( 0 );
	}
	return 0;		
}

void LogisticsVariantDialog::begin()
{
	edits[0].allowIME( false );
	setEntryText( "" );
	// Only the editor that is on screen takes focus: a hidden one keeps it after the player leaves the field, and Enter then goes nowhere.
	if ( hasDefsEditBox() )
		requestDefsEditFocus( kSvVariantEditKey );
	else
		edits[0].setFocus(true);
	setDefsElementText( kSvVariantTitleKey, "SAVE VARIANT" );
	setDefsElementText( kSvVariantPromptKey, "ENTER VARIANT NAME" );


	initVariantList();
	if ( entryText().empty() )
	{
		const LogisticsMech* mech = LogisticsData::instance->getMechToModify();
		std::string base = mech && mech->getVariant() ? mech->getVariant()->getName() : std::string();
		int next = 2;
		const size_t space = base.find_last_of( ' ' );
		if ( space != std::string::npos && space + 1 < base.size() &&
			std::all_of( base.begin() + static_cast<std::string::difference_type>( space + 1 ), base.end(), []( unsigned char c ) { return std::isdigit( c ) != 0; } ) )
		{
			next = std::atoi( base.c_str() + space + 1 ) + 1;
			base.resize( space );
		}
		if ( !base.empty() )
		{
			std::string name;
			do { name = base + " " + std::to_string( next++ ); }
			while ( !LogisticsData::instance->canReplaceVariant( name.c_str() ) );
			setEntryText( name );
			selectedName = name;
		}
	}
	status = RUNNING;
	bPromptOverwrite = 0;
	bDeletePrompt = 0;
	bTranscript = 0;
	
	// change all the texts
	textObjects[0].setText( IDS_DIALOG_VARIANT_SAVE );
	textObjects[1].setText( IDS_DIALOG_VARIANT_LIST );

	buttons[2].setText( IDS_DIALOG_SAVE );


	LogisticsDialog::begin();
}

void LogisticsVariantDialog::beginTranscript()
{
	edits[0].allowIME( true );
	edits[0].setFocus(true);
	if ( hasDefsEditBox() )
		requestDefsEditFocus( kSvVariantEditKey );
	status = RUNNING;
	bPromptOverwrite = 0;
	bDeletePrompt = 0;
	bTranscript = 1;


	initTranscript();
	
	// change all the texts
	textObjects[0].setText( IDS_DIALOG_TRANSCRIPT_SAVE );
	textObjects[1].setText( IDS_DIALOG_TRANSCRIPT_LIST );

	buttons[2].setText( IDS_DIALOG_SAVE );


	LogisticsDialog::begin();


	
}

void LogisticsVariantDialog::initTranscript()
{

	gameListBox.removeAllItems( true );


	for (auto& leafName : mc2::platform::GlobLooseFiles("data" PATH_SEPARATOR "multiplayer" PATH_SEPARATOR "transcripts" PATH_SEPARATOR, "*.txt"))
	{
		char* leaf = leafName.data();
		if (mc2::platform::IsLooseFile((std::string("data" PATH_SEPARATOR "multiplayer" PATH_SEPARATOR "transcripts" PATH_SEPARATOR) + leaf).c_str()) && S_stricmp( leaf, "transcript.txt" ) != 0 )
		{
			auto pEntry = std::make_unique<aAnimTextListItem>(IDS_DIALOG_LIST_FONT);
			*pEntry = templateItem;
			pEntry->setText( leaf );
			pEntry->setColor( edits[0].getColor() );
			gameListBox.AddItem( pEntry.release() );
		}
	}

	setEntryText( "" );

}
void LogisticsVariantDialog::initVariantList()
{
	gameListBox.removeAllItems( true );

	int count = 0;

	LogisticsData::instance->getPlayerVariantNames( nullptr, count );

	if ( count )
	{
		const char** pNames = static_cast<const char**>(MC2_STACK_ALLOC( count * sizeof( char*) ));
		LogisticsData::instance->getPlayerVariantNames( pNames, count );

		int bValid = 0;

		for ( int i = 0; i < count; i++ )
		{
			auto entry = std::make_unique<aAnimTextListItem>(IDS_DIALOG_LIST_FONT);
			aAnimTextListItem* pEntry = entry.get();
			*pEntry = templateItem;
			pEntry->setText( pNames[i] );
			pEntry->setColor( edits[0].getColor() );
			gameListBox.AddItem( entry.release() );
			if ( !LogisticsData::instance->canReplaceVariant( pNames[i] ) )
			{
				pEntry->setState( aListItem::DISABLED );
				pEntry->setColor( 0xff373737 );
			}
			else if ( !bValid )
			{
				pEntry->select();
				setEntryText( (static_cast<aTextListItem*>(pEntry))->getText() );
				selectedName = mc2::str::from_c( ( (static_cast<aTextListItem*>(pEntry))->getText() ) );
				bValid = true;

			}

		}

	}
	
}


void LogisticsVariantDialog::end()
{
	LogisticsDialog::end();
	bTranscript = 0;
}
void LogisticsVariantDialog::update()
{

	if ( bPromptOverwrite )
	{
		LogisticsOKDialog::instance()->update();
		if ( LogisticsOKDialog::instance()->isDone() )
		{
			if ( YES == LogisticsOKDialog::instance()->getStatus() )
			{
				status = YES;
				end();
				bPromptOverwrite = 0;
			}
			else if ( NO == LogisticsOKDialog::instance()->getStatus() )
			{
				bPromptOverwrite = 0;
			}
		}

		return;
	}
	else if ( bDeletePrompt )
	{
		LogisticsOKDialog::instance()->update();
		if ( YES == LogisticsOKDialog::instance()->getStatus() )
		{
			if ( bTranscript )
			{
				FullPathFileName path;
				path.init( "data" PATH_SEPARATOR "multiplayer" PATH_SEPARATOR "transcripts" PATH_SEPARATOR, selectedName.c_str(), ".txt" );

				mc2::platform::RemovePath( path );
				initTranscript();

			}
			else
			{
				LogisticsData::instance->removeVariant( selectedName.c_str() );
				initVariantList();
				selectedName = entryText();
			}
			bDeletePrompt = 0;
			setEntryText( "" );	
		}
		else if ( NO == LogisticsOKDialog::instance()->getStatus() )
		{
			bDeletePrompt = 0;
		}

		return;
	
	}

	LogisticsDialog::update();

	
	gameListBox.update();

	// v2 page list: a click on a row selects it and copies the name to the edit box
	if ( hasDefsUiPage() )
	{
		const int defsItem = getDefsListSelection( kSvVariantListKey );
		if ( defsItem >= 0 && defsItem < gameListBox.GetItemCount() &&
			 defsItem != gameListBox.GetSelectedItem() )
		{
			gameListBox.SelectItem( defsItem );
			const std::string text = mc2::str::from_c( (static_cast<aTextListItem*>(gameListBox.GetItem( defsItem )))->getText() );
			if ( bTranscript || LogisticsData::instance->canReplaceVariant( text.c_str() ) || LogisticsData::instance->canDeleteVariant( text.c_str() ) )
			{
				setEntryText( text );
				selectedName = text;
			}
		}
	}

	if ( userInput->isLeftClick()  )
	{
		if ( gameListBox.pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
		{
			// get selected item
			int item = gameListBox.GetSelectedItem();
			if ( item != -1 )
			{
				for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
				{
					gameListBox.GetItem( i )->setColor( edits[0].getColor() );
				}
				gameListBox.GetItem( item )->setColor( edits[0].getHighlightColor() );
				const std::string text = mc2::str::from_c( (static_cast<aTextListItem*>(gameListBox.GetItem( item )))->getText() );
				setEntryText( text );
				selectedName = text;
			}
		}
		else if ( edits[0].pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
		{
			gameListBox.SelectItem( -1 );
			for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
			{
				gameListBox.GetItem( i )->setColor( edits[0].getColor() );
			}
		}
	}

	std::string text = entryText();
	if ( ( !bTranscript && !LogisticsData::instance->canReplaceVariant( text.c_str() ) ) || text.empty() )
	{
		buttons[2].disable( 1 );	
	}
	else
	{
		buttons[2].disable( 0 );
	}

	if ( bTranscript || LogisticsData::instance->canDeleteVariant( text.c_str() ) )
	{
		if ( bTranscript )
		{
			if ( text.empty() )
				buttons[0].disable( true );
			else
			{
				FullPathFileName path;
				path.init( "data" PATH_SEPARATOR "multiplayer" PATH_SEPARATOR "transcripts" PATH_SEPARATOR, text.c_str(), ".txt" );
				if ( fileExists( path ) )
				{
					buttons[0].disable( 0 );
				}
				else
					buttons[0].disable( 1 );
			}
		}

		else
			buttons[0].disable( 0 );
		
	}
	else
		buttons[0].disable( 1 );

}

void LogisticsVariantDialog::render()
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

		if ( exitAnim.isDone() )
			bDone = true;
	}

	if ( hasDefsUiPage() )
	{
		setDefsListKeyboard( kSvVariantListKey, true, true );
		std::vector<std::string> items;
		const long count = gameListBox.GetItemCount();
		items.reserve( count > 0 ? static_cast<size_t>(count) : 0 );
		for ( long i = 0; i < count; i++ )
		{
			aListItem* item = gameListBox.GetItem( i );
			const aTextListItem* textItem = static_cast<const aTextListItem*>( item );
			const char* text = textItem ? textItem->getText() : nullptr;
			items.push_back( text ? text : "" );
		}
		setDefsListItems( kSvVariantListKey, items );
		setDefsListSelection( kSvVariantListKey, static_cast<int>(gameListBox.GetSelectedItem()) );
	}
	else
	{
		gameListBox.move( xOffset, yOffset );
		gameListBox.render();
		gameListBox.move( -xOffset, -yOffset );
	}
	LogisticsScreen::render( static_cast<int>(xOffset), static_cast<int>(yOffset) );

	if ( bPromptOverwrite || bDeletePrompt )
	{
		LogisticsOKDialog::instance()->render();
	}

}

int	LogisticsVariantDialog::handleMessage ( unsigned long what, unsigned long who )
{
	
	if ( YES == who )
	{
		 selectedName = entryText();
		 bool bFound = 0;

		 // look and see if you are overwriting anything here...
		 for ( int i= 0; i < gameListBox.GetItemCount(); i++ )
		 {
			 if ( mc2::str::iequals( selectedName, mc2::str::from_c( (static_cast<aTextListItem*>(gameListBox.GetItem( i )))->getText() ) ) )
			 {
				 // do prompt here
				 
				const std::string promptString = mc2msg::message<IDS_DIALOG_OVERWRITE_PROMPT>( selectedName );
				LogisticsOKDialog::instance()->setText( IDS_DIALOG_QUIT_PROMPT,
					IDS_DIALOG_NO, IDS_DIALOG_YES );
				LogisticsOKDialog::instance()->setText( promptString.c_str() );
				LogisticsOKDialog::instance()->begin();
				bPromptOverwrite = true;
				bFound = 1;
				break;
			 }
		 }

		 if ( !bFound )
		 {
			status = YES;
			end();
		 }
	}
	if ( NO == who )
	{
		selectedName = "";
		status = NO;
		end();
	}
	if ( DELETE_BUTTON == who )
	{
		selectedName = entryText();
		const std::string promptString = mc2msg::message<IDS_DIALOG_DELETE_PROMPT>( selectedName );

		LogisticsOKDialog::instance()->setText( IDS_DIALOG_QUIT_PROMPT,
					IDS_DIALOG_NO, IDS_DIALOG_YES );
		LogisticsOKDialog::instance()->setText( promptString.c_str() );
		LogisticsOKDialog::instance()->begin();

		bDeletePrompt = true;
	
	}

	return 0;
}

LogisticsAcceptVariantDialog::LogisticsAcceptVariantDialog()
{
}
LogisticsAcceptVariantDialog::~LogisticsAcceptVariantDialog()
{
}
void LogisticsAcceptVariantDialog::begin()
{
	status = RUNNING;
	bPromptOverwrite = 0;
	bDeletePrompt = 0;

	edits[0].allowIME( false );
	edits[0].setFocus(true);


	LogisticsDialog::begin();
}
void LogisticsAcceptVariantDialog::end()
{
	LogisticsVariantDialog::end();
}
void LogisticsAcceptVariantDialog::update()
{
	LogisticsDialog::update();
	
	buttons[1].disable( 0 );

	if ( bPromptOverwrite )
	{
		LogisticsOKDialog::instance()->update();
		if ( YES == LogisticsOKDialog::instance()->getStatus() )
		{
			status = YES;
			bPromptOverwrite = 0;
			end();
		}
		else if ( NO == LogisticsOKDialog::instance()->getStatus() )
		{
			bPromptOverwrite = 0;
		}
	}
	else if ( bDeletePrompt )
	{
		LogisticsOKDialog::instance()->update();
		if ( YES == LogisticsOKDialog::instance()->getStatus() )
		{
			LogisticsData::instance->removeVariant( selectedName.c_str() );
			initVariantList();
			bDeletePrompt = 0;

			selectedName = entryText();
			setEntryText( "" );
		
		}
		else if ( NO == LogisticsOKDialog::instance()->getStatus() )
		{
			bDeletePrompt = 0;
		}
	
	}
	
	gameListBox.update();

	if ( userInput->isLeftClick()  )
	{
		if ( gameListBox.pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
		{
			// get selected item
			int item = gameListBox.GetSelectedItem();
			if ( item != -1 )
			{
				for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
				{
					gameListBox.GetItem( i )->setColor( edits[0].getColor() );
				}
				gameListBox.GetItem( item )->setColor( edits[0].getHighlightColor() );
				const std::string text = mc2::str::from_c( (static_cast<aTextListItem*>(gameListBox.GetItem( item )))->getText() );
				setEntryText( text );
				selectedName = text;
			}
		}
		else if ( edits[0].pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
		{
			gameListBox.SelectItem( -1 );
			for ( int i = 0; i < gameListBox.GetItemCount(); i++ )
			{
				gameListBox.GetItem( i )->setColor( edits[0].getColor() );
			}
		}
	}

	std::string text = entryText();
	if ( text.empty() || !LogisticsData::instance->canReplaceVariant( text.c_str() ) )
	{
		buttons[1].disable( 1 );	
	}
	else
	{
		buttons[1].disable( 0 );
	}

}
void LogisticsAcceptVariantDialog::render()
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

		if ( exitAnim.isDone() )
			bDone = true;
	}

	LogisticsScreen::render( static_cast<int>(xOffset), static_cast<int>(yOffset) );


	if ( bPromptOverwrite || bDeletePrompt )
	{
		LogisticsOKDialog::instance()->render();
	}
		
}

int LogisticsAcceptVariantDialog::init( FitIniFile& file )
{
	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button", "Edit");

	file.seekBlock( "InAnim" );
	enterAnim.init( &file, "" );
	file.seekBlock( "OutAnim" );
	exitAnim.init( &file, "" );

	for ( int i = 0; i < buttonCount; i++ )
		buttons[i].setMessageOnRelease();

	edits[0].limitEntry( 14 );

	for (int i = 0; i < editCount; i++ )
	{
		edits[i].allowWierdChars( 0 );
	}
	return 0;
}

int LogisticsAcceptVariantDialog::handleMessage( unsigned long p1, unsigned long p2)
{
	if ( YES == p2 )
	{
		selectedName = entryText();
		LogisticsVariantDialog::selectedName = selectedName;
		if ( !selectedName.empty() && LogisticsData::instance->getVariant( selectedName.c_str() ) )
		{
			const std::string promptString = mc2msg::message<IDS_DIALOG_OVERWRITE_PROMPT>( selectedName );
			LogisticsOKDialog::instance()->setText( IDS_DIALOG_QUIT_PROMPT, IDS_DIALOG_NO, IDS_DIALOG_YES );
			LogisticsOKDialog::instance()->setText( promptString.c_str() );
			LogisticsOKDialog::instance()->begin();
			bPromptOverwrite = true;
			return 0;
		}
	}
	return LogisticsVariantDialog::handleMessage( p1, p2); 
}
//-------------------------------------------------------------------------------------------------

LogisticsMapInfoDialog::LogisticsMapInfoDialog()
{
}
LogisticsMapInfoDialog::~LogisticsMapInfoDialog()
{
}
void LogisticsMapInfoDialog::end()
{
	statics[10].setTexture( static_cast<unsigned long>(0) );
	statics[10].setColor( static_cast<long>(0) );
}
void LogisticsMapInfoDialog::setMap( mc2::czstring pFileName )
{
	long textureHandle = MissionBriefingScreen::getMissionTGA( pFileName );
	statics[10].setTexture( textureHandle );
	statics[10].setUVs( 0, 127, 127, 0  );
	statics[10].setColor( 0xffffffff );

	// need to set all the map info too....

		FitIniFile file;
		FullPathFileName path;
		path.init( missionPath, pFileName, ".fit" );

		if ( NO_ERR == file.open( path ) )
		{
		
			char missionName[256];
			missionName[0] = 0;
			bool bRes = 0;

			std::string totalText;

			file.seekBlock( "MissionSettings" );
			file.readIdBoolean( "MissionNameUseResourceString", bRes );
			if ( bRes )
			{
				unsigned long lRes;
				file.readIdULong( "MissionNameResourceStringID", lRes );
				cLoadString( lRes, missionName, 255 );
			}
			else
			{
				file.readIdString( "MissionName", missionName, 255 );
			}
	
			// The mission name is an argument, never part of a format string (it may hold %s).
			totalText = mc2msg::message<IDS_MP_LM_MAP_LIST_MAP_NAME>( missionName );
			totalText += "\n";

				unsigned long type = 0;
			file.readIdULong( "MissionType", type );
			totalText += mc2msg::message<IDS_MP_LM_MAP_LIST_TYPE>( loadResourceString( IDS_MP_LM_TYPE0 + type ) );
			totalText += "\n";

			unsigned long numPlayers = 2;

			file.readIdULong( "MaximumNumberOfPlayers", numPlayers );
			totalText += mc2msg::message<IDS_MP_LM_MAP_LIST_MAX_PLAYERS>( numPlayers );
			totalText += "\n";

			textObjects[1].setText( totalText );

			char blurb[4096] = {};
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

			textObjects[2].setText( blurb );

		}

}

int LogisticsMapInfoDialog::init()
{
	FitIniFile file;
	FullPathFileName path;
	path.init( artPath, "mcl_mp_mapinfo", ".fit" );
	if ( NO_ERR != file.open( path ) )
	{
		char buffer2[512];
		(*std::format_to_n( buffer2, sizeof(buffer2) - 1, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)) ).out = '\0');
		Assert( 0, 0, buffer2 );
		return false;	

	}

	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button", "Edit" );		

	file.seekBlock( "InAnim" );
	enterAnim.init( &file, "" );
	file.seekBlock( "OutAnim" );
	exitAnim.init( &file, "" );

	return 1;

}

int	LogisticsMapInfoDialog::handleMessage( unsigned long, unsigned long who )
{
	exitAnim.begin();
	enterAnim.end();
	status = who;

	return 1;
}
//-------------------------------------------------------------------------------------------------

//*************************************************************************************************
// end of file ( LogisticsDialog.cpp )
