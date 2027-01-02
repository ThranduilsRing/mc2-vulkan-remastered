#define LOGISTICSSCREEN_CPP
/*************************************************************************************************\
LogisticsScreen.cpp			: Implementation of the LogisticsScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================// 
\*************************************************************************************************/

#include"logisticsscreen.h"
#include"inifile.h"
#include"asystem.h"
#include"abutton.h"
#include"aedit.h"
#include"err.h"
#include"aanimobject.h"
#include"userinput.h"
#include"UiDefs.h"
#include"menu_focus.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "../GameOS/gameos/gos_profiler.h"
#include <cstdio>
#include <algorithm>

extern long helpTextID;
extern long helpTextHeaderID;
extern thread_local float frameLength;

// see logisticsscreen.h. Default null = stock path.
const char* (*gEquipmentUiTextHook)(long stringId) = nullptr;
std::string helpTextReason;


LogisticsScreen::LogisticsScreen()
{
	statics = nullptr;
	rects = nullptr;
	buttons = nullptr;
	edits = nullptr;
	textObjects = nullptr;
	animObjects = nullptr;	
	defsUiPage = nullptr;
	staticCount = rectCount = buttonCount = textCount = editCount = animObjectsCount = 0;

	helpTextArrayID = -1;
	
	
	fadeInTime = fadeOutTime= fadeTime = 0;
	fadeOutMaxColor = 0xff000000;

	
}

//-------------------------------------------------------------------------------------------------

LogisticsScreen::~LogisticsScreen()
{
	destroy();
}

void LogisticsScreen::destroy()
{
	clear();	

}

void	LogisticsScreen::clear()
{
	if ( statics )
		delete [] statics;

	if ( rects )
		delete [] rects;

	if ( buttons )
		delete  [] buttons;

	if ( edits )
		delete [] edits;

	if ( textObjects )
		delete[] textObjects;

	if ( animObjects )
		delete [] animObjects;

	statics = nullptr;
	rects = nullptr;
	buttons = nullptr;
	edits = nullptr;
	textObjects = nullptr;
	animObjects = nullptr;

	delete defsUiPage;
	defsUiPage = nullptr;

	staticCount = 0;
	rectCount = 0;
	buttonCount = 0;
	editCount= 0;
	textCount = 0;
	animObjectsCount= 0;
}



//-------------------------------------------------------------------------------------------------

void LogisticsScreen::init( FitIniFile& file, const char* staticName, const char* textName, const char* rectName,
					  const char* buttonName, const char* editName, const char* animObjectName, DWORD neverFlush )
{
	ZoneScopedN("LogisticsScreen::init");
	clear();
	long fitStatics = 0, fitRects = 0, fitButtons = 0, fitTexts = 0, fitEdits = 0;
	// A block that exists with count 0 is a stock layout choice; a missing block is a broken mod and is reported.
	bool hasStatics = false, hasRects = false, hasButtons = false, hasTexts = false, hasEdits = false;

	char blockName[256];

	// init statics
	if ( staticName )
	{
		ZoneScopedN("LogisticsScreen::init statics");
		sprintf( blockName, "%s%c", staticName, 's' );
		if ( NO_ERR == file.seekBlock( blockName ) )
		{
			file.readIdLong( "staticCount", staticCount );
			hasStatics = true;
		}
		staticCount = std::max(0L, staticCount);
		fitStatics = staticCount;

		if ( staticCount || layoutNeeds.statics )
		{
			const long alloc = std::max( staticCount, layoutNeeds.statics );
			const long shift = layoutNeeds.staticsAtTail ? alloc - staticCount : 0;
			{
				ZoneScopedN("LogisticsScreen::init statics alloc");
				statics = new aObject[alloc];
			}

			char blockName[128];
			for ( int i = 0; i < staticCount; i++ )
			{
				ZoneScopedN("LogisticsScreen::init static");
				snprintf( blockName, sizeof( blockName ), "%s%d", staticName, i );
				statics[shift + i].init( &file, blockName );
			}
			staticCount = alloc;
		}
	}

	if ( rectName )
	{
		ZoneScopedN("LogisticsScreen::init rects");
		// init rects
		sprintf( blockName, "%s%c", rectName, 's' );
		if ( NO_ERR == file.seekBlock( blockName ) )
		{
			file.readIdLong( "rectCount", rectCount );
			hasRects = true;
		}
		rectCount = std::max(0L, rectCount);
		fitRects = rectCount;
		if ( rectCount || layoutNeeds.rects )
		{
			const long fitN = rectCount;
			rectCount = std::max( rectCount, layoutNeeds.rects );
			{
				ZoneScopedN("LogisticsScreen::init rects alloc");
				rects = new aRect[rectCount];
			}

			char blockName[128];
			for ( int i = 0; i < fitN; i++ )
			{
				ZoneScopedN("LogisticsScreen::init rect");
				snprintf( blockName, sizeof( blockName ), "%s%d", rectName, i );
				rects[i].init( &file, blockName );
			}
		}
	}

	
	// init buttons
	if ( buttonName )
	{
		ZoneScopedN("LogisticsScreen::init buttons");
		sprintf( blockName, "%s%c", buttonName, 's' );
		if ( NO_ERR == file.seekBlock( blockName ) )
		{
			file.readIdLong( "buttonCount", buttonCount );
			hasButtons = true;
		}
		buttonCount = std::max(0L, buttonCount);
		fitButtons = buttonCount;

		if ( buttonCount || layoutNeeds.buttons )
		{
			char blockName[128];
			const long fitN = buttonCount;
			// Padding buttons are hidden, have no ID, and are never addChild'ed.
			buttonCount = std::max( buttonCount, layoutNeeds.buttons );
			{
				ZoneScopedN("LogisticsScreen::init buttons alloc");
				buttons = new aAnimButton[buttonCount];
			}
			for (long i = fitN; i < buttonCount; ++i)
			{
				buttons[i].setID(-1);
				buttons[i].showGUIWindow(false);
			}
			for ( int i = 0; i < fitN; i++ )
			{
				ZoneScopedN("LogisticsScreen::init button");
				snprintf( blockName, sizeof( blockName ), "%s%d", buttonName, i );
				buttons[i].init( file, blockName );
				addChild( &buttons[i] );
			}
		}
	}

	// init texts
	if ( textName )
	{
		ZoneScopedN("LogisticsScreen::init texts");
		sprintf( blockName, "%s%c", textName, 's' );
		if ( NO_ERR == file.seekBlock( blockName ) )
		{
			if ( NO_ERR != file.readIdLong( "TextEntryCount", textCount ) )
				file.readIdLong( "TextCount", textCount );
			hasTexts = true;
		}
		textCount = std::max(0L, textCount);
		fitTexts = textCount;
		if ( textCount || layoutNeeds.texts )
		{
			const long fitN = textCount;
			textCount = std::max( textCount, layoutNeeds.texts );
			{
				ZoneScopedN("LogisticsScreen::init texts alloc");
				textObjects = new aText[textCount];
			}
			char blockName[64];
			for ( int i = 0; i < fitN; i++ )
			{
				ZoneScopedN("LogisticsScreen::init text");
				snprintf( blockName, sizeof( blockName ), "%s%d", textName, i );
				textObjects[i].init( &file, blockName );
			}

		}
	}

	if ( editName )
	{
		ZoneScopedN("LogisticsScreen::init edits");
		sprintf( blockName, "%s%c", editName, 's' );
		if ( NO_ERR == file.seekBlock( blockName ) )
		{
			if ( NO_ERR != file.readIdLong( "EditCount", editCount ) )
				file.readIdLong( "EditCount", editCount );
			hasEdits = true;
		}
		editCount = std::max(0L, editCount);
		fitEdits = editCount;
		if ( editCount || layoutNeeds.edits )
		{
			const long fitN = editCount;
			editCount = std::max( editCount, layoutNeeds.edits );
			{
				ZoneScopedN("LogisticsScreen::init edits alloc");
				edits = new aEdit[editCount];
			}
			char blockName[64];
			for ( int i = 0; i < fitN; i++ )
			{
				ZoneScopedN("LogisticsScreen::init edit");
				snprintf( blockName, sizeof( blockName ), "%s%d", editName, i );
				edits[i].init( &file, blockName );
			}

		}
	}

	if ( layoutNeeds.screen
		&& ( ( staticName && ( fitStatics ? fitStatics < layoutNeeds.statics : !hasStatics && layoutNeeds.statics ) )
			|| ( rectName && ( fitRects ? fitRects < layoutNeeds.rects : !hasRects && layoutNeeds.rects ) )
			|| ( buttonName && ( fitButtons ? fitButtons < layoutNeeds.buttons : !hasButtons && layoutNeeds.buttons ) )
			|| ( textName && ( fitTexts ? fitTexts < layoutNeeds.texts : !hasTexts && layoutNeeds.texts ) )
			|| ( editName && ( fitEdits ? fitEdits < layoutNeeds.edits : !hasEdits && layoutNeeds.edits ) ) ) )
	{
		// Warn-level: the screen runs on inert padding. Not counted by the smoke content budget.
		std::fprintf( stderr, "[CONTENT] kind=layout path=%s msg=short FIT padded to stock size (have/need) statics=%ld/%ld rects=%ld/%ld buttons=%ld/%ld texts=%ld/%ld edits=%ld/%ld%s\n",
			layoutNeeds.screen, fitStatics, layoutNeeds.statics, fitRects, layoutNeeds.rects,
			fitButtons, layoutNeeds.buttons, fitTexts, layoutNeeds.texts, fitEdits, layoutNeeds.edits,
			layoutNeeds.staticsAtTail ? " statics_at_tail=1" : "" );
	}

	if ( animObjectName )
	{
		ZoneScopedN("LogisticsScreen::init animObjects");
		sprintf( blockName, "%s%c", animObjectName, 's' );
		if ( NO_ERR == file.seekBlock( blockName ) )
		{
			file.readIdLong( "Count", animObjectsCount );
			animObjectsCount = std::max( 0L, animObjectsCount );

			if ( animObjectsCount )
			{
				{
					ZoneScopedN("LogisticsScreen::init animObjects alloc");
					animObjects = new aAnimObject[animObjectsCount];
				}
				char blockName[64];
				for ( int i = 0; i < animObjectsCount; i++ )
				{
					ZoneScopedN("LogisticsScreen::init animObject");
					snprintf( blockName, sizeof( blockName ), "%s%d", animObjectName, i );
					animObjects[i].init( &file, blockName, neverFlush );
				}
				
			}
		}
	}

	if (UiDefs::gameOsUiDefsEnabled())
	{
		const std::string replacementPath = UiDefs::replacementPathForLegacyFit(file.getFilename());
		if (!replacementPath.empty())
		{
			defsUiPage = new UiDefs::GameOSPage();
			if (!defsUiPage->load(replacementPath.c_str()))
			{
				delete defsUiPage;
				defsUiPage = nullptr;
			}
		}
	}
}

bool LogisticsScreen::tryInitDefsOnly(const char* legacyFitPath)
{
	clear();
	if (!UiDefs::gameOsUiDefsEnabled() || !legacyFitPath || !*legacyFitPath)
		return false;
	const std::string replacementPath = UiDefs::replacementPathForLegacyFit(legacyFitPath);
	if (replacementPath.empty())
		return false;
	defsUiPage = new UiDefs::GameOSPage();
	if (!defsUiPage->load(replacementPath.c_str()))
	{
		delete defsUiPage;
		defsUiPage = nullptr;
		return false;
	}
	return true;
}

bool LogisticsScreen::loadDefsPageVariant(const char* legacyFitPath, const char* variant)
{
	if (!UiDefs::gameOsUiDefsEnabled() || !legacyFitPath || !*legacyFitPath)
		return false;
	std::string path = UiDefs::replacementPathForLegacyFit(legacyFitPath);
	const size_t dot = path.rfind(".fit");
	if (path.empty() || dot == std::string::npos)
		return false;
	path.insert(dot, variant);
	auto* page = new UiDefs::GameOSPage();
	if (!page->load(path.c_str()))
	{
		delete page;
		return false;
	}
	delete defsUiPage;
	defsUiPage = page;
	return true;
}

bool LogisticsScreen::useSoloMissionFrame(int mountX, int mountY, bool modsPanel)
{
	return defsUiPage && defsUiPage->useSoloMissionFrame(mountX, mountY, modsPanel);
}

aButton* LogisticsScreen::getButton( long who )
{
	for ( int i = 0; i < buttonCount; i++ )
	{
		if ( buttons[i].getID() == who )
		{
			return &buttons[i];
		}
	}

	return nullptr;
}

//-------------------------------------------------------------------------------------------------
aButton* LogisticsScreen::getButtonByIndex( long index )
{
	if ( index >= 0 && index < buttonCount )
		return &buttons[index];

	return nullptr;
}

aRect* LogisticsScreen::getRect( long who )
{
	if ((who >= 0) && (who < rectCount))
	{
		return &rects[who];
	}

	return nullptr;
}

//-------------------------------------------------------------------------------------------------
// The EXPERIMENTAL / CLASSIC switch by keyboard: the two halves are the last two stops of the page's own focus ring
// (UiDefs.cpp updateKeyboardFocus, gui/menu_focus.h), so one key cycle acts on one control. This registers the switch for the
// frame and returns the half the ring activated (0 or 1) on Enter or Space release; -1 otherwise.
int LogisticsScreen::layoutKeyActivation( bool allowed )
{
	mc2::menufocus::setLayoutSwitch( this, allowed );
	const int half = mc2::menufocus::takeLayoutActivation( this );
	layoutFocus = mc2::menufocus::layoutHolds( this ) ? mc2::menufocus::layoutSlot().focus : -1;
	return half;
}

//-------------------------------------------------------------------------------------------------
void LogisticsScreen::update()
{
	updateRanThisFrame = true;
	for ( int i = 0; i < staticCount; i++ )
	{
		statics[i].update();
	}

	if (defsUiPageUsable())
	{
		// Sub-pages mounted inside a parent screen (e.g. options tabs inside
		// OptionsScreenWrapper) live at a non-zero global offset; the hit-test
		// transform in GameOSPage::update must match the same offset used by
		// render() below or clicks land on the wrong elements.
		defsUiPage->update(this, globalX(), globalY());
	}
	else
	{
		for (int i = 0; i < buttonCount; i++ )
		{
			buttons[i].update();
		}
	}

	for (int i = 0; i < textCount; i++ )
		textObjects[i].update();

	for (int i = 0; i < rectCount; i++ )
		rects[i].update();

	// help text
	if ( helpTextArrayID != -1 && helpTextArrayID < textCount )
	{
		if ( ::helpTextID )
		{

			std::string helpText;
			char tmp[1024];
		//	if ( helpTextHeaderID )
		//	{
		//		cLoadString( helpTextHeaderID, tmp, 255 );
		//		helpText = tmp;
		//		helpText.MakeUpper();
		//		helpText += '\n';
		//	}

			// an ADD-filled component's help id has no
			// string-table entry; the hook (installed by the game, null in
			// EditRel) resolves it from the def. Miss -> stock path unchanged.
			const char* addText =
				gEquipmentUiTextHook ? gEquipmentUiTextHook( helpTextID ) : nullptr;
			if ( addText )
			{
				strncpy( tmp, addText, 1023 );
				tmp[1023] = 0;
			}
			else if ( helpTextID == kHelpReasonOnly )
				tmp[0] = 0;
			else
				cLoadString( helpTextID, tmp, 1024 );
			helpText = tmp;
			if ( !helpTextReason.empty() )
			{
				if ( !helpText.empty() )
					helpText += '\n';
				helpText += helpTextReason;
			}
			defsHelpHovered = !defsHelpTextKey.empty() && setDefsElementText( defsHelpTextKey, helpText );
			textObjects[helpTextArrayID].setText( defsHelpHovered ? std::string() : helpText );
		}
		else
		{
			defsHelpHovered = false;
			textObjects[helpTextArrayID].setText( "" );
			if ( !defsHelpTextKey.empty() )
				setDefsElementText( defsHelpTextKey, "" );
		}
	}

	if (!hasDefsEditBox()) {
		for (int i = 0; i < editCount; i++ )
			edits[i].update();
	}

	for (int i = 0; i < animObjectsCount; i++ )
		animObjects[i].update();

//	if ( gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED )
//	{
//		if ( getButton( 50 /*MB_MSG_NEXT*/ ) )
//		{
//			if ( getButton(50 )->isEnabled() )
//				handleMessage( aMSG_LEFTMOUSEDOWN, 50 );
//		}
//	}
//	if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED )
//	{
//		if ( getButton( 57 /*MB_MSG_MAINMENU*/ ) )
//		{
//			if ( getButton(57 )->isEnabled() )
//				handleMessage( aMSG_LEFTMOUSEDOWN, 57 );
//		}

//	}

	helpTextID = 0;
	helpTextReason.clear();


}


void LogisticsScreen::resetDefsKeyboardFocus()
{
	if ( defsUiPage ) defsUiPage->resetKeyboardFocus();
}

bool LogisticsScreen::hasDefsUiPage() const
{
	return defsUiPage && defsUiPage->isLoaded();
}

// a loaded page that rendered zero draw commands
// (version-skewed defs/ui package) must not own the
// screen -- render()/update() fall back to the legacy path. The page renders
// once to be measured (first frame), then yields.
bool LogisticsScreen::defsUiPageUsable() const
{
	return defsUiPage && defsUiPage->isLoaded()
		&& (defsUiPage->isLegacyPassthrough() || defsUiPage->lastRenderProducedOutput());
}

bool LogisticsScreen::rendersDefsPageOverlay() const
{
	// see header. ImGui-layer content only when
	// the page is usable AND not a passthrough (passthrough renders the
	// legacy widget set in the GameOS layer beneath ImGui).
	return defsUiPageUsable() && defsUiPage && !defsUiPage->isLegacyPassthrough();
}

bool LogisticsScreen::allAnimObjectsDone() const
{
	for ( int i = 0; i < animObjectsCount; i++ )
	{
		if ( !animObjects[i].isDone() )
			return false;
	}
	return true;
}


// inverted bridging for defs-page screens.
// 1) blackClearLegacyLayer: opaque black quad in the LEGACY (GameOS HUD)
//    layer so stray/stale legacy draws can never ghost through beneath the
//    ImGui page. Front-end only -- in mission (HUD scale active) the screen
//    behind a dialog/options page must stay visible.
// 2) renderUncoveredLegacyWidgets: every legacy widget WITHOUT a mirroring
//    defs-page element (coversLegacySection) renders through the canvas-aware
//    gui bridge -- visible by default, page coverage is the opt-out. Kills the
//    invisible-widget whack-a-mole: a control the page forgot still shows,
//    correctly scaled, instead of silently vanishing.
static void blackClearLegacyLayer()
{
	if ( gos_GetHudScaleActive() )
		return;   // in mission: never blank the world behind dialog pages
	GUI_RECT full = { 0, 0, Environment.screenWidth, Environment.screenHeight };
	drawRect( full, 0xff000000 );
}

void LogisticsScreen::renderUncoveredLegacyWidgets( int xOffset, int yOffset )
{
	if ( !defsUiPage || !defsUiPage->isLoaded() || defsUiPage->isLegacyPassthrough() )
		return;

	aObject::beginGuiBridgeCanvas();
	for ( int i = 0; i < rectCount; i++ )
	{
		if ( defsUiPage->coversLegacyControl( "Rect", i ) ) continue;
		rects[i].move( xOffset, yOffset );
		rects[i].render();
		rects[i].move( -xOffset, -yOffset );
	}
	for ( int i = 0; i < staticCount; i++ )
	{
		if ( defsUiPage->coversLegacyControl( "Static", i ) ) continue;
		statics[i].move( xOffset, yOffset );
		statics[i].render();
		statics[i].move( -xOffset, -yOffset );
	}
	for ( int i = 0; i < buttonCount; i++ )
	{
		if ( defsUiPage->coversLegacyControl( "Button", i ) ) continue;
		buttons[i].move( xOffset, yOffset );
		buttons[i].render();
		buttons[i].move( -xOffset, -yOffset );
	}
	for ( int i = 0; i < textCount; i++ )
	{
		if ( defsUiPage->coversLegacyControl( "Text", i ) ) continue;
		textObjects[i].move( xOffset, yOffset );
		textObjects[i].render();
		textObjects[i].move( -xOffset, -yOffset );
	}
	aObject::endGuiBridge();
}

//-------------------------------------------------------------------------------------------------
void LogisticsScreen::render()
{
	if ( !isShowing() )
		return;

	// defsUiPageUsable (not just isLoaded) --
	// a page that rendered zero draw commands yields the screen back to the
	// legacy path below instead of black-clearing over nothing.
	if (defsUiPageUsable())
	{
		// Passthrough: render the full legacy element set first so legacy
		// content (options controls, planet art, etc.) shows beneath the overlay.
		if (defsUiPage->isLegacyPassthrough()) {
			for (int i = 0; i < rectCount; i++)
				if (!rects[i].bOutline && (rects[i].getColor() & 0xff000000) == 0xff000000)
					rects[i].render();
			for (int i = 0; i < staticCount; i++)
				statics[i].render();
			for (int i = 0; i < rectCount; i++)
				if (rects[i].bOutline)
					rects[i].render();
			for (int i = 0; i < rectCount; i++)
				if ((rects[i].getColor() & 0xff000000) != 0xff000000)
					rects[i].render();
			for (int i = 0; i < buttonCount; i++)
				buttons[i].render();
			for (int i = 0; i < textCount; i++)
				textObjects[i].render();
			for (int i = 0; i < editCount; i++)
				edits[i].render();
			for (int i = 0; i < animObjectsCount; i++)
				animObjects[i].render();
		}

		// Legacy aEdit renders only when the defs page has no visible GuiEditBox
		// for this screen.  When GuiEditBox is present it owns the edit widget
		// and renders in the ImGui window layer; the legacy edit would double-draw.
		if (!defsUiPage->isLegacyPassthrough() && !hasDefsEditBox()) {
			for ( int i = 0; i < editCount; i++ )
				edits[i].render();
		}

		// Static GuiAnimation snapshots stand down when the screen owns live
		// legacy animObjects; the aObject GUI bridge below renders the real
		// objects with their actual keyframe playback (fades, slides).
		// black-clear the legacy layer beneath the page.
		if ( !defsUiPage->isLegacyPassthrough() )
			blackClearLegacyLayer();

		defsUiPage->setSuppressAnimationElements( animObjectsCount > 0 && !defsUiPage->isLegacyPassthrough() );
		// Sub-pages mounted inside a parent screen (e.g. options tabs inside
		// OptionsScreenWrapper, mounted at a non-zero offset within the
		// metal frame) draw at raw page-local coordinates unless the
		// parent's global position is folded into the scale transform here.
		defsUiPage->render(globalX(), globalY());

		// legacy widgets the page does NOT cover render
		// bridged on top (visible by default; page coverage = opt-out).
		renderUncoveredLegacyWidgets( 0, 0 );

		if ( animObjectsCount > 0 )
		{
			// animObject coordinates live in legacy Environment space; the
			// ImGui HUD layer draws in display space.
			// canvas-aware bridge (matches the page transform).
			aObject::beginGuiBridgeCanvas();
			for ( int i = 0; i < animObjectsCount; i++ )
				animObjects[i].render();
			aObject::endGuiBridge();
		}

		// Fades must go through the ImGui layer here: the legacy drawRect is
		// a GameOS HUD draw, which composites BEFORE GuiRuntime::Render(), so
		// it would dim the 3D scene but sit underneath the defs UI page.
		if ( fadeOutTime )
		{
			fadeTime += frameLength;
			long color = interpolateColor( 0,fadeOutMaxColor, fadeTime/fadeOutTime );
			{
				// DrawUiRect takes DISPLAY pixels; Environment
				// is the 800x600 logical canvas, so this fade only dimmed the
				// top-left 800x600 corner of a real-res display (transient corner
				// dim during fade-in). Cover the whole display, flanks included.
				float fdw = (float)Environment.screenWidth, fdh = (float)Environment.screenHeight;
				GuiRuntime::GetDisplaySize( fdw, fdh );
				GuiRuntime::DrawUiRect( 0.f, 0.f, fdw, fdh, (unsigned int)color, true );
			}
		}
		else if ( fadeInTime && fadeInTime > fadeTime )
		{
			fadeTime += frameLength;
			long color = interpolateColor( fadeOutMaxColor, 0, fadeTime/fadeInTime );
			{
				// DrawUiRect takes DISPLAY pixels; Environment
				// is the 800x600 logical canvas, so this fade only dimmed the
				// top-left 800x600 corner of a real-res display (transient corner
				// dim during fade-in). Cover the whole display, flanks included.
				float fdw = (float)Environment.screenWidth, fdh = (float)Environment.screenHeight;
				GuiRuntime::GetDisplaySize( fdw, fdh );
				GuiRuntime::DrawUiRect( 0.f, 0.f, fdw, fdh, (unsigned int)color, true );
			}
		}
		return;
	}

	for (int i = 0; i < rectCount; i++ )
	{
		if ( !rects[i].bOutline && 
			( (rects[i].getColor() & 0xff000000) == 0xff000000 ) )
			rects[i].render();
	}


	for (int i = 0; i < staticCount; i++ )
		statics[i].render();

	for (int i = 0; i < rectCount; i++ )
	{
		if ( rects[i].bOutline )
			rects[i].render();
	}

	// transparencies after statics
	for (int i = 0; i < rectCount; i++ )
	{
		if ( (rects[i].getColor() & 0xff000000) != 0xff000000 )
			rects[i].render();
	}


	for (int  i = 0; i < buttonCount; i++ )
		buttons[i].render();

	for (int  i = 0; i < textCount; i++ )
	{
		textObjects[i].render();
	}

	for (int  i = 0; i < editCount; i++ )
		edits[i].render( );

	for (int  i = 0; i < animObjectsCount; i++ )
		animObjects[i].render();



	if ( fadeOutTime )
	{
		fadeTime += frameLength;
		long color = interpolateColor( 0,fadeOutMaxColor, fadeTime/fadeOutTime );
		GUI_RECT rect = { 0,0, Environment.screenWidth, Environment.screenHeight };
		drawRect( rect, color );
	}
	else if ( fadeInTime && fadeInTime > fadeTime )
	{
		fadeTime += frameLength;
		long color = interpolateColor( fadeOutMaxColor, 0, fadeTime/fadeInTime );
		GUI_RECT rect = { 0,0, Environment.screenWidth, Environment.screenHeight };
		drawRect( rect, color );
	}
	

}

void LogisticsScreen::renderLegacy()
{
	if ( !isShowing() )
		return;

	for (int i = 0; i < rectCount; i++)
		if (!rects[i].bOutline && (rects[i].getColor() & 0xff000000) == 0xff000000)
			rects[i].render();

	for (int i = 0; i < staticCount; i++)
		statics[i].render();

	for (int i = 0; i < rectCount; i++)
		if (rects[i].bOutline)
			rects[i].render();

	for (int i = 0; i < rectCount; i++)
		if ((rects[i].getColor() & 0xff000000) != 0xff000000)
			rects[i].render();

	for (int i = 0; i < buttonCount; i++)
		buttons[i].render();

	for (int i = 0; i < textCount; i++)
		textObjects[i].render();

	for (int i = 0; i < editCount; i++)
		edits[i].render();

	for (int i = 0; i < animObjectsCount; i++)
		animObjects[i].render();
}

long LogisticsScreen::getStatus()
{
	if ( status != RUNNING && fadeOutTime )
	{
		if ( fadeTime > fadeOutTime )
		{
			return status;
		}
		else
			return RUNNING; // fake it until done fading
	}

	return status;
}

void LogisticsScreen::render( int xOffset, int yOffset )
{
	if ( !isShowing() )
		return;

	// same zero-draw fail-soft as render above.
	if (defsUiPageUsable())
	{
		// Passthrough: render legacy first so it appears beneath the overlay.
		if (defsUiPage->isLegacyPassthrough()) {
			for (int i = 0; i < rectCount; i++)
				if (!rects[i].bOutline && (rects[i].getColor() & 0xff000000) == 0xff000000)
					rects[i].render();
			for (int i = 0; i < staticCount; i++)
				statics[i].render();
			for (int i = 0; i < rectCount; i++)
				if (rects[i].bOutline)
					rects[i].render();
			for (int i = 0; i < rectCount; i++)
				if ((rects[i].getColor() & 0xff000000) != 0xff000000)
					rects[i].render();
			for (int i = 0; i < buttonCount; i++)
				buttons[i].render();
			for (int i = 0; i < textCount; i++)
				textObjects[i].render();
			for (int i = 0; i < editCount; i++) {
				edits[i].move(xOffset, yOffset);
				edits[i].render();
				edits[i].move(-xOffset, -yOffset);
			}
			for (int i = 0; i < animObjectsCount; i++) {
				animObjects[i].move(xOffset, yOffset);
				animObjects[i].render();
				animObjects[i].move(-xOffset, -yOffset);
			}
		}

		// Same as render(): legacy aEdit only when no visible GuiEditBox owns it.
		if (!defsUiPage->isLegacyPassthrough() && !hasDefsEditBox()) {
			for ( int i = 0; i < editCount; i++ )
			{
				edits[i].move( xOffset, yOffset );
				edits[i].render();
				edits[i].move( -xOffset, -yOffset );
			}
		}

		// black-clear + uncovered-widget pass (see render).
		if ( !defsUiPage->isLegacyPassthrough() )
			blackClearLegacyLayer();

		defsUiPage->setSuppressAnimationElements( animObjectsCount > 0 && !defsUiPage->isLegacyPassthrough() );
		defsUiPage->render(globalX() + xOffset, globalY() + yOffset);

		renderUncoveredLegacyWidgets( xOffset, yOffset );

		if ( animObjectsCount > 0 )
		{
			// canvas-aware bridge (matches the page transform).
			aObject::beginGuiBridgeCanvas();
			for ( int i = 0; i < animObjectsCount; i++ )
			{
				// Same move/render/restore the legacy offset path uses; the
				// offsets are Environment-space and scale inside the bridge.
				animObjects[i].move( xOffset, yOffset );
				animObjects[i].render();
				animObjects[i].move( -xOffset, -yOffset );
			}
			aObject::endGuiBridge();
		}

		// Same as render(): fades over a defs UI page must composite in the
		// ImGui layer, not as a GameOS HUD draw underneath it.
		if ( fadeOutTime )
		{
			fadeTime += frameLength;
			long color = interpolateColor( 0,0xff000000, fadeTime/fadeOutTime );
			{
				// DrawUiRect takes DISPLAY pixels; Environment
				// is the 800x600 logical canvas, so this fade only dimmed the
				// top-left 800x600 corner of a real-res display (transient corner
				// dim during fade-in). Cover the whole display, flanks included.
				float fdw = (float)Environment.screenWidth, fdh = (float)Environment.screenHeight;
				GuiRuntime::GetDisplaySize( fdw, fdh );
				GuiRuntime::DrawUiRect( 0.f, 0.f, fdw, fdh, (unsigned int)color, true );
			}
		}
		else if ( fadeInTime && fadeInTime > fadeTime )
		{
			fadeTime += frameLength;
			long color = interpolateColor( 0xff000000, 0, fadeTime/fadeInTime );
			{
				// DrawUiRect takes DISPLAY pixels; Environment
				// is the 800x600 logical canvas, so this fade only dimmed the
				// top-left 800x600 corner of a real-res display (transient corner
				// dim during fade-in). Cover the whole display, flanks included.
				float fdw = (float)Environment.screenWidth, fdh = (float)Environment.screenHeight;
				GuiRuntime::GetDisplaySize( fdw, fdh );
				GuiRuntime::DrawUiRect( 0.f, 0.f, fdw, fdh, (unsigned int)color, true );
			}
		}
		return;
	}
	
	for (int i = 0; i < rectCount; i++ )
	{
		if ( !rects[i].bOutline&& 
			( (rects[i].getColor() & 0xff000000) == 0xff000000 ) )
		{
			rects[i].move( xOffset, yOffset );
			rects[i].render();
			rects[i].move( -xOffset, -yOffset );
		}
	}


	for (int  i = 0; i < staticCount; i++ )
	{
		statics[i].move( xOffset, yOffset );
		statics[i].render();
		statics[i].move( -xOffset, -yOffset );
	}

	for (int  i = 0; i < rectCount; i++ )
	{
		if ( rects[i].bOutline )
		{
			rects[i].move( xOffset, yOffset );
			rects[i].render();
			rects[i].move( -xOffset, -yOffset );
		}
	}

	// transparencies after statics
	for (int  i = 0; i < rectCount; i++ )
	{
		if ( (rects[i].getColor() & 0xff000000) != 0xff000000 )
		{
			rects[i].move( xOffset, yOffset );
			rects[i].render();
			rects[i].move( -xOffset, -yOffset );
		}
	}

	for (int  i = 0; i < buttonCount; i++ )
	{
		buttons[i].move( xOffset, yOffset );
		buttons[i].render();
		buttons[i].move( -xOffset, -yOffset );
	}

	for (int  i = 0; i < textCount; i++ )
	{
		textObjects[i].move( xOffset, yOffset );
		textObjects[i].render();
		textObjects[i].move( -xOffset, -yOffset );
	}

	for (int  i = 0; i < editCount; i++ )
	{
		edits[i].move( xOffset, yOffset );
		edits[i].render();
		edits[i].move( -xOffset, -yOffset );
	}

	for (int  i = 0; i < animObjectsCount; i++ )
	{
		animObjects[i].move( xOffset, yOffset );
		animObjects[i].render();
		animObjects[i].move( -xOffset, -yOffset );
	}

	if ( fadeOutTime )
	{
		fadeTime += frameLength;
		long color = interpolateColor( 0,0xff000000, fadeTime/fadeOutTime );
		GUI_RECT rect = { 0,0, Environment.screenWidth, Environment.screenHeight };
		drawRect( rect, color );
	}
	else if ( fadeInTime && fadeInTime > fadeTime )
	{
		fadeTime += frameLength;
		long color = interpolateColor( 0xff000000, 0, fadeTime/fadeInTime );
		GUI_RECT rect = { 0,0, Environment.screenWidth, Environment.screenHeight };
		drawRect( rect, color );
	}




}

LogisticsScreen::LogisticsScreen( const LogisticsScreen& src )
{
	copyData( src );
}
LogisticsScreen& LogisticsScreen::operator=( const LogisticsScreen& src )
{
	copyData( src );
	return *this;
}

void LogisticsScreen::copyData( const LogisticsScreen& src )
{
	if ( &src != this )
	{
		destroy();
		defsUiPage = nullptr;

		rectCount = src.rectCount;
		if ( rectCount )
		{
			rects = new aRect[rectCount];
			for (int i = 0; i < src.rectCount; i++ )
			{
				rects[i] = (src.rects[i]);
			}
		}

		staticCount = src.staticCount;
		if ( staticCount )
		{
			statics = new aObject[staticCount];
			for ( int i = 0; i < staticCount; i++ )
			{  
				statics[i] = src.statics[i];
			}
		}

		buttonCount = src.buttonCount;
		if ( buttonCount )
		{
			buttons = new aAnimButton[buttonCount];
			for ( int i = 0; i < buttonCount; i++ )
			{
				buttons[i] = src.buttons[i];
			}
		}

		textCount = src.textCount;
		if ( textCount )
		{
			textObjects = new aText[textCount];
			for ( int i = 0; i < textCount; i++ )
			{
				textObjects[i] = src.textObjects[i];
			}
		}

		animObjectsCount = src.animObjectsCount;
		if ( animObjectsCount )
		{
			animObjects = new aAnimObject[animObjectsCount];
			for ( int i = 0; i < animObjectsCount; i++ )
				animObjects[i] = src.animObjects[i];
		}

		editCount = src.editCount;
		if ( editCount )
		{
			edits = new aEdit[editCount];
			for ( int i = 0; i < editCount; i++ )
				edits[i] = src.edits[i];
		}

	}
}

void  LogisticsScreen::moveTo( long xPos, long yPos )
{
	long xOffset = xPos - globalX();
	long yOffset = yPos - globalY();

	aObject::init( xPos, yPos, 800, 600 );


	move( xOffset, yOffset );
}

void  LogisticsScreen::move( long xOffset, long yOffset )
{
	for (int i = 0; i < rectCount; i++ )
	{
		rects[i].move( xOffset, yOffset );
	}


	for (int  i = 0; i < staticCount; i++ )
	{
		statics[i].move( xOffset, yOffset );
	}

	for (int  i = 0; i < buttonCount; i++ )
	{
		buttons[i].move( xOffset, yOffset );
	}

	for (int  i = 0; i < textCount; i++ )
	{
		textObjects[i].move( xOffset, yOffset );
	}

	for (int  i = 0; i < editCount; i++ )
		edits[i].move( xOffset, yOffset );

	for (int  i = 0; i < animObjectsCount; i++ )
		animObjects[i].move( xOffset, yOffset );

}


bool	LogisticsScreen::inside( long x, long y)
{
	if (defsUiPage && defsUiPage->isLoaded())
		return defsUiPage->inside(x, y, globalX(), globalY());

	for ( int i = 0; i < staticCount; i++ )
	{
		if ( statics[i].pointInside( x, y ) )
			return true;
	}

	for (int  i = 0; i < buttonCount; i++ )
	{
		if ( buttons[i].pointInside( x, y ) )
			return true;
	}

	for (int  i = 0; i < textCount; i++ )
	{
		if ( 	textObjects[i].pointInside( x, y ) )
			return true;
	}

	for (int  i = 0; i < rectCount; i++ )
	{
		if ( rects[i].pointInside( x, y ) )
			return true;
	}

	for (int  i = 0; i < animObjectsCount; i++ )
	{
		if ( animObjects[i].pointInside( x, y ) )
			return true;
	}

		return false;

	return false;
}

void LogisticsScreen::begin()
{

	for ( int i = 0; i < animObjectsCount; i++ )
		animObjects[i].begin();

	status = RUNNING;

	gos_KeyboardFlush();
}

bool LogisticsScreen::setDefsListItems(const std::string& key, const std::vector<std::string>& items)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setListItems(key, items);
}

bool LogisticsScreen::setDefsListKeyboard(const std::string& key, bool arrowKeys, bool keepScroll)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setListKeyboard(key, arrowKeys, keepScroll);
}

bool LogisticsScreen::setDefsListSkippedRows(const std::string& key, const std::vector<unsigned char>& skipped)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setListSkippedRows(key, skipped);
}

bool LogisticsScreen::wrapDefsListText(const std::string& key, const std::string& text,
	std::vector<std::string>& outLines)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->wrapListItemText(key, text, outLines);
}

bool LogisticsScreen::setDefsListItemColors(const std::string& key, const std::vector<unsigned int>& colors)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setListItemColors(key, colors);
}

bool LogisticsScreen::getDefsDeploymentSlots(const char* pageKey, std::array<std::array<long,4>,12>& slots)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	for (int i = 0; i < 12; i++)
	{
		const std::string key = std::string(pageKey) + ".image.dep_team_combo_item_" + std::to_string(i + 1);
		if (!defsUiPage->getElementPageRect(key, slots[i][0], slots[i][1], slots[i][2], slots[i][3])) return false;
	}
	return true;
}

bool LogisticsScreen::getDefsElementPageRect(const std::string& key, long& x, long& y, long& w, long& h)
{
	return defsUiPage && defsUiPage->isLoaded() && defsUiPage->getElementPageRect(key, x, y, w, h);
}

bool LogisticsScreen::placeOnDefsElement(aObject& widget, const std::string& key)
{
	long x = 0, y = 0, w = 0, h = 0;
	if (!getDefsElementPageRect(key, x, y, w, h)) return false;
	widget.moveTo(x, y);
	widget.resize(w, h);
	return true;
}

bool LogisticsScreen::drawDefsButtonArt(const std::string& key, float x, float y, float w, float h,
	const char* label, int fontSize, bool pressed)
{
	return defsUiPage && defsUiPage->drawButtonArt(key, x, y, w, h, label, fontSize, pressed);
}

void LogisticsScreen::collectUiMap(std::vector<mc2::uimap::Item>& out) const
{
	if (!updateRanThisFrame)
		return;
	std::vector<mc2::uimap::Item> mine;
	collectUiMapItems(mine);
	mc2::uimap::dropTaken(mine, [this](float x, float y) { return uiMapPointTaken(x, y); });
	out.insert(out.end(), mine.begin(), mine.end());
}

void LogisticsScreen::collectUiMapItems(std::vector<mc2::uimap::Item>& out) const
{
	if (defsUiPageUsable())
	{
		// The same offset update() hit-tests with.
		defsUiPage->collectClickable(const_cast<LogisticsScreen*>(this), globalX(), globalY(), out);
		return;
	}
	const float cw = Environment.screenWidth > 0 ? float(Environment.screenWidth) : 800.f;
	const float ch = Environment.screenHeight > 0 ? float(Environment.screenHeight) : 600.f;
	for (int i = 0; i < buttonCount; i++)
	{
		aAnimButton& b = buttons[i];
		out.push_back({"button", b.getID(), b.globalLeft() / cw, b.globalTop() / ch, b.width() / cw, b.height() / ch,
			b.isEnabled(), b.isShowing(), std::string()});
	}
}

bool LogisticsScreen::getDefsElementScreenRect(const std::string& key, float& x, float& y, float& w, float& h)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->getElementScreenRect(key, x, y, w, h);
}

void LogisticsScreen::drawDefsRect(float x, float y, float w, float h, unsigned int color, bool filled)
{
	GuiRuntime::DrawUiRect(x, y, w, h, color, filled);
}

bool LogisticsScreen::setDefsSliderValue(const std::string& key, int value)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setSliderValue(key, value);
}

int LogisticsScreen::getDefsSliderValue(const std::string& key) const
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return 0;
	return defsUiPage->getSliderValue(key);
}

int LogisticsScreen::getDefsListItemCount(const std::string& key) const
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return 0;
	return defsUiPage->getListItemCount(key);
}

int LogisticsScreen::getDefsListSelection(const std::string& key) const
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return -1;
	return defsUiPage->getListSelection(key);
}

void LogisticsScreen::setDefsListSelection(const std::string& key, int index)
{
	if (defsUiPage && defsUiPage->isLoaded())
		defsUiPage->setListSelection(key, index);
}

bool LogisticsScreen::hasDefsEditBox() const
{
	return defsUiPage && defsUiPage->isLoaded() && defsUiPage->hasEditBox();
}

bool LogisticsScreen::getDefsEditText(const std::string& key, std::string& text) const
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->getEditText(key, text);
}

bool LogisticsScreen::setDefsEditText(const std::string& key, const std::string& text)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setEditText(key, text);
}

bool LogisticsScreen::isAnyDefsEditBoxFocused() const
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->isAnyEditBoxFocused();
}

void LogisticsScreen::requestDefsEditFocus(const std::string& key)
{
	if (defsUiPage && defsUiPage->isLoaded())
		defsUiPage->requestEditFocus(key);
}

bool LogisticsScreen::setDefsElementText(const std::string& key, const std::string& text)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementText(key, text);
}

bool LogisticsScreen::setDefsElementTextColor(const std::string& key, unsigned int argb)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementTextColor(key, argb);
}

bool LogisticsScreen::setDefsElementDisabled(const std::string& key, bool disabled)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementDisabled(key, disabled);
}

bool LogisticsScreen::setDefsElementLookDisabled(const std::string& key, bool lookDisabled)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementLookDisabled(key, lookDisabled);
}

bool LogisticsScreen::setDefsElementHelpReason(const std::string& key, const std::string& reason)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementHelpReason(key, reason);
}

bool LogisticsScreen::setDefsElementVisible(const std::string& key, bool visible)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementVisible(key, visible);
}

bool LogisticsScreen::setDefsElementShiftY(const std::string& key, int shiftY)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementShiftY(key, shiftY);
}

bool LogisticsScreen::setDefsElementRect(const std::string& key, long x, long y, long w, long h, bool textRect)
{
	return defsUiPage && defsUiPage->isLoaded() && defsUiPage->setElementRect(key, x, y, w, h, textRect);
}

bool LogisticsScreen::getDefsElementBaseRect(const std::string& key, long& x, long& y, long& w, long& h, bool textRect)
{
	return defsUiPage && defsUiPage->isLoaded() && defsUiPage->getElementBaseRect(key, x, y, w, h, textRect);
}

void LogisticsScreen::restoreDefsElementRects()
{
	if (defsUiPage && defsUiPage->isLoaded()) defsUiPage->restoreElementRects();
}

bool LogisticsScreen::setDefsElementTexture(const std::string& key, const std::string& texturePath)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementTexture(key, texturePath);
}

bool LogisticsScreen::setDefsElementTextureNode(const std::string& key, long textureNode)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementTextureNode(key, textureNode);
}

bool LogisticsScreen::setDefsElementGosTexture(const std::string& key, unsigned int gosHandle)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementGosTexture(key, gosHandle);
}

bool LogisticsScreen::setDefsElementImageRegion(const std::string& key, const std::string& texturePath,
	int uvX, int uvY, int uvW, int uvH, int dstX, int dstY, int dstW, int dstH,
	bool legacyUvSpace, int uvSheet)
{
	if (!defsUiPage || !defsUiPage->isLoaded()) return false;
	return defsUiPage->setElementImageRegion(key, texturePath, uvX, uvY, uvW, uvH, dstX, dstY, dstW, dstH, legacyUvSpace, uvSheet);
}


//*************************************************************************************************
// end of file ( LogisticsScreen.cpp )
