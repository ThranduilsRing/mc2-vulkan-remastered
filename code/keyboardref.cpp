#define KEYBOARDREF_CPP
/*************************************************************************************************\
KeyboardRef.cpp			: Implementation of the KeyboardRef component.
//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"keyboardref.h"
#include "debug_layout_guards.h"
#include"mclib.h"
#include "../res/resource.h"
#include"missiongui.h"
#include"utilities.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "mc2fmt.h"
#include "wasd_layout.h"
#include "Gates/render_options.h"
#include <cmath>
#include <string>

constexpr auto CTRL = 0x10000000;
constexpr auto SHIFT = 0x01000000;
constexpr auto ALT = 0x00100000;
constexpr auto WAYPT = 0x20000000;


KeyboardRef::KeyboardRef(  )
:	listItemTemplate( IDS_KEYBOARD_REF_FONT ),
	listItemTemplate2( IDS_KEYBOARD_REF_FONT )
{
}

KeyboardRef::~KeyboardRef()
{
	listBox.destroy();
}

//-------------------------------------------------------------------------------------------------

int KeyboardRef::init()
{
	// clear out old stuff first
	clear();


    //sebi:
    const int resolutions[] = {     640,    1024,       1280,       1600,       1920};
    const char* const str_resolutions[] = { "_640", "_1024",    "_1280",    "_1600",    "_1920"};
    bool b_search_for_best_resolution = true;
    int suitable_res = 0;

    for(int i=0;i<sizeof(resolutions)/sizeof(resolutions[0]);++i) {
        if(Environment.screenWidth == resolutions[i]) {
            suitable_res = i;
            b_search_for_best_resolution = false;
            break;
        }
    }

    if(b_search_for_best_resolution) {
        int min_pos_dist = 10000;
        MC2_LOG(Render, Debug, "Not native resolution, selecting closest matching resolution for loading screens");
        for(int i=0;i<sizeof(resolutions)/sizeof(resolutions[0]);++i) {
            int dst = resolutions[i] - Environment.screenWidth;
            if(dst >=0 && dst < min_pos_dist) {
                min_pos_dist = dst;
                suitable_res = i;
            }
        }
        // Wider than every layout (2560, 3440, 3840...): the largest one with a defs page, not the 640 one stretched 4-6x.
        if(min_pos_dist == 10000) suitable_res = 3;
    }
    const char* Appendix = str_resolutions[suitable_res];
    //

	FullPathFileName path;

	char fileName[256];
	S_snprintf(fileName, 256, "mcui_keyref%s", Appendix);
    path.init( artPath, fileName, ".fit" );

	FitIniFile file;
	file.open( path );

	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button" );

	// A missing or short layout leaves rects null; the code below needs Rect2 and Button0.
	if ( !mc2::dbg_guard::layoutHasSlots( rectCount, 3 ) || !mc2::dbg_guard::layoutHasSlots( buttonCount, 1 ) )
	{
		MC2_LOG(Io, Warn, "[KEYREF] layout {} has {} rect(s) and {} button(s), needs 3 and 1; key reference page disabled", mc2::fmt::safe(fileName), rectCount, buttonCount);
		file.close();
		ready_ = false;
		return false;
	}

	// The rows go where the defs page draws their frame: its page rect (localWidth x localHeight of that .fit)
	// scaled to screen units, which the GUI bridge maps onto the same canvas the page fills.
	static const int pageW[] = { 800, 1024, 1280, 1600, 0 };
	static const int pageH[] = { 600,  768, 1024, 1200, 0 };
	long px = 0, py = 0, pw = 0, ph = 0;
	if ( pageW[suitable_res] > 0 && getDefsElementPageRect( std::string( "game." ) + fileName + ".rect.keyref_scroll_box_outline", px, py, pw, ph ) )
	{
		const double kx = (double)Environment.screenWidth / pageW[suitable_res];
		const double ky = (double)Environment.screenHeight / pageH[suitable_res];
		listBox.init( std::lround( px * kx ), std::lround( py * ky ), std::lround( pw * kx ), std::lround( ph * ky ) );
		MC2_LOG(Io, Info, "[KEYREF] list box {} {} {} {} (page {}x{}, screen {}x{})", listBox.left(), listBox.top(), listBox.width(), listBox.height(), pageW[suitable_res], pageH[suitable_res], Environment.screenWidth, Environment.screenHeight);
	}
	else
		listBox.init( rects[2].left(), rects[2].top(), rects[2].width(), rects[2].height() );

	file.close();

	path.init( artPath, "mcui_keyref_entry", ".fit" );
	file.open( path );

	listItemTemplate.init( file, "Text0" );
	listItemTemplate2.init( file, "Text1" );

	buttons[0].setMessageOnRelease( );

	ready_ = true;
	return true;
}

void KeyboardRef::update()
{
	if ( !ready_ )
		return;
	listBox.update();
	LogisticsScreen::update();
}

void KeyboardRef::render()
{
	if ( !ready_ )
		return;
	GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
	drawRect( rect, 0xff000000 );

	LogisticsScreen::render();
	// The defs page composites above legacy HUD draws. Put dynamic rows on it.
	const bool bridged = defsUiPageUsable();
	if (bridged) aObject::beginGuiBridgeCanvas();
	listBox.render();
	if (bridged) aObject::endGuiBridge();
}

void KeyboardRef::reseed( MissionInterfaceManager::Command* commands )
{
	if ( !ready_ )
		return;
	listBox.removeAllItems( true );

	char shift[32];
	char control[32];
	char alt[32];
	char descText[128];
	char keysString[128];

	cLoadString( IDS_SHIFT, shift, 31 );
	cLoadString( IDS_CONTROL, control, 31 );
	cLoadString( IDS_ALT, alt, 31 );

	// first count the number of hotTexts
	long count = 0;
	for ( int i = 0; i < MAX_COMMAND; i++ )
	{
		if ( commands[i].hotKeyDescriptionText != -1 )
		{
			count++;
		}
	}

	const auto addRow = [&]( const char* keys, const char* desc )
	{
		aTextListItem* item = new aTextListItem( IDS_KEYBOARD_REF_FONT );
		*item = listItemTemplate;
		item->setText( keys );
		item->setAlignment( 1 );

		listBox.AddItem( item );

		long yVal = item->y();

		item = new aTextListItem( IDS_KEYBOARD_REF_FONT );
		*item = listItemTemplate2;
		long xVal = listItemTemplate2.left();
		item->setText( desc );
		item->setAlignment( 0 );

		listBox.AddItem( item );

		item->moveTo( xVal + listBox.left(), yVal );
	};

	// WASD layout: a pan row, plus the two moved commands that have no stock help text, so every moved key is listed.
	const bool wasdOn = mc2::options::current().wasdLayout;
	for (int i = 0; i <= (wasdOn ? MAX_COMMAND + 3 : MAX_COMMAND); i++ )
	{
		const bool wheel = i == MAX_COMMAND;
		const bool pan = i == MAX_COMMAND + 1;
		const int extraCmd = i == MAX_COMMAND + 2 ? mc2::wasdkeys::kDefaultAttack : i == MAX_COMMAND + 3 ? mc2::wasdkeys::kConserveAmmo : -1;
		const bool noKey = wheel || pan;
		if ( wheel || pan || extraCmd >= 0 || commands[i].hotKeyDescriptionText != -1 )
		{
			if (wheel) strcpy(descText, "Zoom in / out (mouse wheel only)");
			else if (pan) strcpy(descText, "Pan camera (arrow keys too)");
			else if (extraCmd >= 0) strcpy(descText, extraCmd == mc2::wasdkeys::kDefaultAttack ? "Default attack" : "Conserve ammo");
			else cLoadString( commands[i].hotKeyDescriptionText, descText, 127 );
			long key = noKey ? 0 : commands[extraCmd >= 0 ? extraCmd : i].key;
			const char* pKey = wheel ? "Mouse wheel" : pan ? "W / A / S / D" : gos_DescribeKey( (key & 0x000fffff) << 8 );
			strcpy( keysString, pKey );

			if ( ((key & SHIFT)) )
			{
				strcat( keysString, " + " );
				strcat( keysString, shift );
			}
		
			if ( ((key & CTRL)) )
			{
				strcat( keysString, " + " );
				strcat( keysString, control );
			}
				
			if ( ((key & ALT)) )
			{
				strcat( keysString, " + " );
				strcat( keysString, alt );
			}

			addRow( keysString, descText );
		}
	}

	// Fixed keys that have no command text: the tactical views, order keys without a help string and the options key.
	const struct { const char* keys; const char* desc; } extras[] = {
		{ "F6", "Tactical overview" },
		{ "F7", "Sensor rings" },
		{ "Shift+F8", "Weapon range rings" },
		{ "H", "Hold position" },
		{ "Q", "Alpha strike" },
		{ "N", "Next nav marker" },
		{ "Shift+E", "Add visible units to selection" },
		{ "F2-F5", "Camera views" },
		{ "Ctrl+F2-F5", "Save camera views" },
		{ "Ctrl+O", "Options" },
	};
	for ( const auto& row : extras )
		addRow( row.keys, row.desc );
}

int	KeyboardRef::handleMessage( unsigned long who, unsigned long )
{
	return MissionInterfaceManager::instance()->toggleHotKeys();
}



//*************************************************************************************************
// end of file ( KeyboardRef.cpp )
