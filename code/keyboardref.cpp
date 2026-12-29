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
#include "../res/strings.res.h"
#include"missiongui.h"
#include"utilities.h"
#include "wasd_layout.h"
#include <algorithm>
#include <iterator>
#include "mc2fmt.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "../GameOS/gameos/gos_render.h"
#include "../GameOS/gameos/utils/mc2log.h"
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

	// The first layout at least as wide as the canvas wins; a wider canvas gets the 1600 page, the largest one with a defs page.
	constexpr int pageWidths[] = {640, 1024, 1280, 1600};
	const int canvasWidth = Environment.screenWidth;
	const auto page = std::ranges::find_if(pageWidths,
		[canvasWidth](int width) { return width >= canvasWidth; });
	const auto slot = page == std::end(pageWidths) ? 3 : page - std::begin(pageWidths);
	const int pageWidth = pageWidths[slot];
	if (canvasWidth != pageWidth)
		MC2_LOG(Render, Debug, "Key reference canvas {} selects layout {}", canvasWidth, pageWidth);
	char pageName[32];
	mc2::fmt::to_buf(pageName, "mcui_keyref_{}", pageWidth);
	FullPathFileName path;
	path.init(artPath, pageName, ".fit");

	FitIniFile file;
	file.open( path );

	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button" );

	// A missing or short layout leaves rects null; the code below needs Rect2 and Button0.
	if ( !mc2::dbg_guard::layoutHasSlots( rectCount, 3 ) || !mc2::dbg_guard::layoutHasSlots( buttonCount, 1 ) )
	{
		MC2_LOG(Io, Warn, "[KEYREF] layout {} has {} rect(s) and {} button(s), needs 3 and 1; key reference page disabled", mc2::fmt::safe(pageName), rectCount, buttonCount);
		file.close();
		ready_ = false;
		return false;
	}

	// The rows go where the defs page draws their frame: its page rect (localWidth x localHeight of that .fit)
	// scaled to screen units, which the GUI bridge maps onto the same canvas the page fills.
	static const int pageW[] = { 800, 1024, 1280, 1600, 0 };
	static const int pageH[] = { 600,  768, 1024, 1200, 0 };
	long px = 0, py = 0, pw = 0, ph = 0;
	if ( pageW[slot] > 0 && getDefsElementPageRect( std::string( "game." ) + pageName + ".rect.keyref_scroll_box_outline", px, py, pw, ph ) )
	{
		const double kx = (double)Environment.screenWidth / pageW[slot];
		const double ky = (double)Environment.screenHeight / pageH[slot];
		listBox.init( std::lround( px * kx ), std::lround( py * ky ), std::lround( pw * kx ), std::lround( ph * ky ) );
		MC2_LOG(Io, Info, "[KEYREF] list box {} {} {} {} (page {}x{}, screen {}x{})", listBox.left(), listBox.top(), listBox.width(), listBox.height(), pageW[slot], pageH[slot], Environment.screenWidth, Environment.screenHeight);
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
	float dw = 0.f, dh = 0.f;
	if ( GuiRuntime::GetDisplaySize( dw, dh ) && dw > 0.f )
	{
		int x = 0, y = 0, w = 0, h = 0;
		gos_ComputeUiCanvasBox( static_cast<int>( dw ), static_cast<int>( dh ), &x, &y, &w, &h );
		drawDefsRect( static_cast<float>( x ), static_cast<float>( y ), static_cast<float>( w ), static_cast<float>( h ), 0xff000000, true );
	}
	else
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

	// WASD layout: a pan row, plus the two moved commands that have no stock help text, so every moved key is listed.
	const bool wasdOn = mc2::options::current().wasdLayout;
	const int last = wasdOn ? MAX_COMMAND + 3 : MAX_COMMAND;
	static const char* const kHeadings[] = { "UNITS", "ORDERS", "CAMERA", "VIEW", "GAME" };
	int order[160], orderCount = 0;
	for ( int g = 0; g < 5; ++g )
	{
		order[orderCount++] = -1 - g;
		for ( int i = 0; i <= last; ++i )
		{
			const bool wheel = i == MAX_COMMAND;
			const bool pan = i == MAX_COMMAND + 1;
			const bool extra = i >= MAX_COMMAND + 2 && i <= MAX_COMMAND + 3;
			if ( !wheel && !pan && !extra && commands[i].hotKeyDescriptionText == -1 )
				continue;
			const int group =
				( wheel || pan || ( i >= 30 && i <= 33 ) || ( i >= 38 && i <= 41 ) ) ? 2 :
				( i == 10 || ( i >= 25 && i <= 27 ) || i == 67 ) ? 0 :
				( i == 61 || i == 71 ) ? 3 :
				( i == 34 || i == 36 || i == 62 || i == 99 || i == 100 ) ? 4 : 1;
			if ( group == g )
				order[orderCount++] = i;
		}
	}
	const bool twoCols = listBox.width() >= 1100.f;
	const long colStep = twoCols ? static_cast<long>( listBox.width() / 2.f ) : 0;
	long colY[2] = { static_cast<long>( listBox.top() ), static_cast<long>( listBox.top() ) };
	int col = 0;

	for ( int s = 0; s < orderCount; ++s )
	{
		const int i = order[s];
		if ( i < 0 )
			col = twoCols && -1 - i >= 2 ? 1 : 0;
		const long x = static_cast<long>( listBox.left() ) + col * colStep;
		const long y = colY[col];
		aTextListItem* item = new aTextListItem( IDS_KEYBOARD_REF_FONT );
		if ( i < 0 )
		{
			*item = listItemTemplate2;
			item->setText( kHeadings[-1 - i] );
			item->setAlignment( 0 );
			item->setColor( 0xffc66600 );
			listBox.AddItem( item );
			item->moveTo( x + 7, y );
			colY[col] += 23;
			continue;
		}
		const bool wheel = i == MAX_COMMAND;
		const bool pan = i == MAX_COMMAND + 1;
		const int extraCmd = i == MAX_COMMAND + 2 ? mc2::wasdkeys::kDefaultAttack : i == MAX_COMMAND + 3 ? mc2::wasdkeys::kConserveAmmo : -1;
		const bool noKey = wheel || pan;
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

		*item = listItemTemplate;
		item->setText( keysString );
		item->setAlignment( 1 );
		listBox.AddItem( item );
		item->moveTo( x + 7, y );

		item = new aTextListItem( IDS_KEYBOARD_REF_FONT );
		*item = listItemTemplate2;
		item->setText( descText );
		item->setAlignment( 0 );
		listBox.AddItem( item );
		item->moveTo( x + 203, y );
		colY[col] += 23;
	}
}

int	KeyboardRef::handleMessage( unsigned long who, unsigned long )
{
	return MissionInterfaceManager::instance()->toggleHotKeys();
}



//*************************************************************************************************
// end of file ( KeyboardRef.cpp )
