#include "../GameOS/gameos/ui_texture.h"
#include <array>
#include "../mclib/texture_assets.h"
#define PAUSEWINDOW_CPP
/*************************************************************************************************\
PauseWindow.cpp			: Implementation of the PauseWindow component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"pausewindow.h"
#include"controlgui.h"
#include "../res/strings.res.h"
#include"userinput.h"
#include"missiongui.h"
#include"logisticsdialog.h"
#include"gamesound.h"
#include"mission.h"
#include"logisticsdata.h"
#include"multplyr.h"
#include"gameos.hpp"        // PAUSE-IMGUI-SLICE-1: gos_ComputeHudCanvasBox + Environment; gos_GetGLTextureName
#include"abutton.h"
#include"pilot_drive.h"
#include"mc2fmt.h"
#include"imgui.h"           // PAUSE-IMGUI-SLICE-1: ImGui pause page
#include"hud_imgui_font.h"  // FONT-IMGUI-SLICE-1: legacy bitmap-font text
#include"render_submissions.h"          // PAUSE-IMGUI-SLICE-2: mc2::textures::ready() (baked frame load)
#include<cstdint>           // PAUSE-IMGUI-SLICE-2: intptr_t (ImTextureID cast)
#include<cstdio>

// NOTE (MERGE-WAVE-1): nifty slice-B pause panel (no such gate) superseded
// by ui-phase1 PAUSE-IMGUI slices (field-tested). hudimguipanel.h retained for tab registry.
#include"hudimguipanel.h"
#include "Gates/render_options.h"
#include "menu_focus.h"
#include "imgui.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()
#include "mc2fmt.h"
#include <utility>

extern thread_local float frameLength;

extern bool bInvokeOptionsScreenFlag;
extern long helpTextHeaderID;
extern long helpTextID;
extern unsigned long scenarioResult;
		
extern bool loadInMissionSave;
extern bool saveInMissionSave;

static constexpr long kPauseBindShift = 0x01000000, kPauseBindCtrl = 0x10000000, kPauseBindAlt = 0x00100000;

bool aborted = false;

MoveInfo PauseWindow::moveInfo[8] = 
{
	0.0f,	820.f,
	0.04f,	820.f,
	0.28f,	661.f,
	.36f,	678.f,
	.44f,	661.f,
	.52f,	666.f,
	.60f,	661.f,
	3.00f,  661.f
};

// The panel hangs off the right of the 16:9 HUD canvas. On a wider window the canvas is centred, so the panel would
// float inside the screen: this is the shift (a fraction of the surface width, applied after the canvas remap) that puts
// the canvas-right edge on the visible right edge, where the right button cluster sits. 0 on 16:9 and 4:3.
static float pausePanelRightShiftFx()
{
	int bx = 0, by = 0, bw = Environment.drawableWidth, bh = Environment.drawableHeight;
	gos_ComputeHudCanvasBox( Environment.drawableWidth, Environment.drawableHeight, &bx, &by, &bw, &bh );
	mc2::VisibleFractions vis{ 0.0f, 0.0f, 1.0f, 1.0f };
	gos_GetVisibleRectFractions( &vis.left, &vis.top, &vis.right, &vis.bottom );
	return mc2::videoPanelCornerShift( vis, static_cast<float>(bx), static_cast<float>(by), static_cast<float>(bw),
		static_cast<float>(bh), static_cast<float>(Environment.drawableWidth), static_cast<float>(Environment.drawableHeight) ).fx;
}

// The same shift in the pre-canvas authored space the panel rects and hud-inverse mouse points live in (x units).
static float pausePanelRightShiftHudX()
{
	int bx = 0, by = 0, bw = Environment.drawableWidth, bh = Environment.drawableHeight;
	gos_ComputeHudCanvasBox( Environment.drawableWidth, Environment.drawableHeight, &bx, &by, &bw, &bh );
	if ( bw <= 0 || Environment.drawableWidth <= 0 )
		return 0.0f;
	const float canvasFx = static_cast<float>(bw) / static_cast<float>(Environment.drawableWidth);
	return pausePanelRightShiftFx() * static_cast<float>(Environment.screenWidth) / canvasFx;
}

PauseWindow::PauseWindow()
{
	buttons = nullptr;
	buttonData = nullptr;
	buttonCount = 0;
	statics = nullptr;
	staticCount = 0;

	finalReference = 0;
	currentTime = 0;
	objectivesAlreadyOn = 0;
	bPromptToQuit = bPromptToAbort = bPromptToLoad = 0;

}

//-------------------------------------------------------------------------------------------------

PauseWindow::~PauseWindow()
{
	if ( buttons )
		buttons.reset();
	if  ( buttonData )
		buttonData.reset();
	if ( statics )
		statics.reset();
}

void PauseWindow::update()
{
	// PAUSE-IMGUI-SLICE-3: MC2_BOOT_PAUSED_CONFIRM=abort|exit fixture (default
	// unset -> byte-identical). ONCE, after the pause menu slide-in has settled,
	// invoke the ABORT MISSION / EXIT GAME confirm dialog through the SAME
	// handleClick() path a user click takes (sets bPromptToAbort/bPromptToQuit +
	// LogisticsOKDialog setText/begin). Headless agents cannot click the pause
	// buttons, so this is the capture fixture for the confirm dialogs (same
	// pattern as MC2_BOOT_PAUSED). Registered (Trace).
	{
		static const std::string s_confirmText = mc2::gate::str<"MC2_BOOT_PAUSED_CONFIRM">();   // "" when unset or empty
		static const char* s_confirm = s_confirmText.c_str();
		static bool s_confirmDone = false;
		if ( s_confirm[0] && !s_confirmDone && currentTime > 0.7f
			&& !bPromptToQuit && !bPromptToAbort && !bPromptToLoad )
		{
			s_confirmDone = true;
			handleClick( _stricmp( s_confirm, "exit" ) == 0 ? EXIT : RESTART );
		}
	}

	if ( bPromptToQuit || bPromptToAbort || bPromptToLoad )
	{
		if ( imguiPauseEnabled() )
		{
			// PAUSE-IMGUI-SLICE-3: the ImGui page owns dialog rendering/input —
			// advance only the enter/exit anims + bDone latch (the legacy rect
			// hit-test runs at unremapped screen coords and would double-handle
			// or cross-fire clicks). YES/NO come from the ImGui buttons in
			// renderImGuiConfirm(), which call the SAME handleMessage() the
			// legacy buttons send; the status handling below is shared verbatim.
			LogisticsOKDialog::instance()->updateAnimsOnly();

			// Keyboard mirror of LogisticsDialog::update(): RETURN=YES (gated
			// on the enter anim, like legacy), ESCAPE=NO (ungated, like legacy).
			if ( LogisticsOKDialog::instance()->getEnterAnim().isDone()
				&& gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED )
				LogisticsOKDialog::instance()->handleMessage( aMSG_LEFTMOUSEDOWN, LogisticsScreen::YES );
			if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED )
				LogisticsOKDialog::instance()->handleMessage( aMSG_LEFTMOUSEDOWN, LogisticsScreen::NO );
		}
		else
			LogisticsOKDialog::instance()->update();
		if ( LogisticsOKDialog::instance()->getStatus() == LogisticsScreen::YES )
		{
			if ( bPromptToQuit )
				gos_TerminateApplication();
			else if ( bPromptToLoad )
				loadInMissionSave = true;
			else {
				//if (MPlayer) {
				//	MPlayer->leaveSession();
				//	}
				//else
				scenarioResult = mis_PLAYER_LOST_BIG;
				aborted = true;
			}

			bPromptToQuit = bPromptToAbort = bPromptToLoad = 0;
		}
		else if ( LogisticsOKDialog::instance()->getStatus() == LogisticsScreen::NO )
		{
			if ( LogisticsOKDialog::instance()->isDone() )
				bPromptToQuit = bPromptToAbort = bPromptToLoad = 0;
		}		
		
	}
	
	// UI-ASPECT-ANCHOR-1: the pause menu is HUD chrome — drawn canvas-remapped
	// by flushHUDBatch, not band-scaled — so hit-test in the same space (the canvas inverse only).
	// Raw getMouseX left the click rects at the pre-remap screen position
	// (clicks landed right of the drawn buttons on wide displays).
	float mouseX = userInput->normMouseX() * Environment.screenWidth;
	float mouseY = userInput->normMouseY() * Environment.screenHeight;
	gos_HudCanvasInversePoint(mouseX, mouseY);   // the panel is not band-scaled: the band inverse would move the click off the button at UI scale Largest
	mouseX -= pausePanelRightShiftHudX();   // the panel is drawn shifted to the visible right edge
	if ( mc2::pilot::enabled() && mc2::pilot::menuOpen() )
	{
		// Trace only: the pointer in pause-menu space, and the dialog buttons in the raw space aButton::update tests.
		if ( confirmDialogUp() )
		{
			aButton* no = LogisticsOKDialog::instance()->getButton( LogisticsScreen::NO );
			aButton* yes = LogisticsOKDialog::instance()->getButton( LogisticsScreen::YES );
			const float rx = static_cast<float>( userInput->getMouseX() ), ry = static_cast<float>( userInput->getMouseY() );
			int hit = -1;
			if ( no && no->pointInside( userInput->getMouseX(), userInput->getMouseY() ) ) hit = LogisticsScreen::NO;
			if ( yes && yes->pointInside( userInput->getMouseX(), userInput->getMouseY() ) ) hit = LogisticsScreen::YES;
			mc2::pilot::noteMenuPointer( "dialog", rx, ry, hit, yes ? yes->left() : 0.f, yes ? yes->top() : 0.f, no ? no->left() : 0.f, no ? no->top() : 0.f );
		}
		else
		{
			int hit = -1;
			for ( int i = 0; i < buttonCount; i++ )
				if ( buttons[i].location[0].x <= mouseX && mouseX <= buttons[i].location[2].x && mouseY >= buttons[i].location[0].y && mouseY <= buttons[i].location[1].y )
					hit = i;
			const ControlButton* ex = buttonById(EXIT);
			mc2::pilot::noteMenuPointer( "menu", mouseX, mouseY, hit, ex ? ex->location[0].x : 0.f, ex ? ex->location[0].y : 0.f, ex ? ex->location[2].x : 0.f, ex ? ex->location[1].y : 0.f );
		}
	}

	if (auto* b = buttonById(OBJECTIVES))
		b->press(ControlGui::instance->objectivesStarted());

	if ( currentTime != 0 )
	{
		currentTime += frameLength;
		float p0 = 0.f;
		float p1 = 0.f;
		float t0 = 0.f;
		float t1 = 0.f;
		// figure out position based on time
		for ( int j = 0; j < 7; j++ )
		{
			if ( moveInfo[j].time <= currentTime && moveInfo[j+1].time > currentTime )
			{
				t0 = moveInfo[j].time;
				t1 = moveInfo[j + 1].time;
				p0 = -(800.f - moveInfo[j].position)  + (static_cast<float>(Environment.screenWidth));
				p1 = -(800.f - moveInfo[j + 1].position) + (static_cast<float>(Environment.screenWidth));
				break;
			}
		}
		if ( p1 )
		{
			float dT = currentTime - t0;
			float currentPosition = p0 + dT * ( (p1 - p0)/(t1 -t0) );
			float delta = currentPosition - currentPos;
			currentPos += delta;

			for ( int i = 0; i < buttonCount; i++ )
			{
				buttons[i].move( delta, 0 );
			}

			for (int i = 0; i < staticCount; i++ )
			{
				statics[i].move( delta, 0 );				
			}


			for (auto & background : backgrounds)
			{
				float dif = background.right - background.left;
				background.left = .5 + currentPos;
				background.right = .5 + currentPos + dif;
			}
		}
	}



	// PAUSE-IMGUI-SLICE-1: when the ImGui pause page owns rendering, ImGui
	// handles button clicks — skip the legacy rect hit-test so a click is not
	// double-handled (once by ImGui, once here). Dialog/save/objectives-hotkey
	// logic below still runs.
	for ( int i = 0; !imguiPauseEnabled() && i < buttonCount; i++ )
	{
		if ( buttons[i].location[0].x <= mouseX && mouseX <= buttons[i].location[2].x
				&& mouseY >= buttons[i].location[0].y && mouseY <= buttons[i].location[1].y  )
		{
			if ( buttons[i].isEnabled() )
			{
				helpTextHeaderID = buttonData[i].helpTextHeader;
				helpTextID = buttonData[i].helpTextID;

				long lastX = mouseX - userInput->getMouseXDelta();
				long lastY = mouseY - userInput->getMouseYDelta();

				if ( buttons[i].location[0].x >= lastX || lastX >= buttons[i].location[2].x
				|| lastY <= buttons[i].location[0].y || lastY >= buttons[i].location[1].y )
				{
					soundSystem->playDigitalSample( LOG_HIGHLIGHTBUTTONS );
				}

				if ( buttons[i].state != ControlButton::PRESSED )
					buttons[i].makeAmbiguous( true );
			}
			else
			{
				helpTextHeaderID = 0;
				helpTextID = 0;
				continue;
			}

			if ( !confirmDialogUp() && userInput->leftMouseReleased() && !userInput->wasLeftDrag() )
			{
				{
					handleClick( buttons[i].ID );
				}
			}
		}
		else if ( buttons[i].isEnabled() && buttons[i].state != ControlButton::PRESSED  )
			buttons[i].makeAmbiguous( 0 );
	}

	// KeyboardMenus: the same focus navigator as the defs pages over the enabled buttons. A confirmation dialog owns the keys
	// (LogisticsOKDialog::update reads Enter and Escape), so the menu takes none while one is up.
	if ( !imguiPauseEnabled() && !confirmDialogUp() && currentTime > 0.f && mc2::options::current().keyboardMenus )
	{
		std::vector<mc2::menufocus::Item> items( static_cast<size_t>( buttonCount ) );
		for ( int i = 0; i < buttonCount; i++ )
		{
			const auto& l = buttons[i].location;
			items[i] = { static_cast<int>( l[0].x ), static_cast<int>( l[0].y ), static_cast<int>( l[2].x - l[0].x ), static_cast<int>( l[1].y - l[0].y ), buttons[i].isEnabled() };
		}
		const auto pressed = []( gosEnum_KeyIndex k ) { return gos_GetKeyStatus( k ) == KEY_PRESSED; };
		using K = mc2::menufocus::Key;
		const bool shift = gos_GetKeyStatus( KEY_LSHIFT ) != KEY_FREE || gos_GetKeyStatus( KEY_RSHIFT ) != KEY_FREE;
		const K key = pressed( KEY_TAB ) ? ( shift ? K::Prev : K::Next ) : pressed( KEY_UP ) ? K::Up : pressed( KEY_DOWN ) ? K::Down
			: pressed( KEY_LEFT ) ? K::Left : pressed( KEY_RIGHT ) ? K::Right : K::None;
		if ( userInput->leftMouseReleased() )
			keyFocus = -1;	// a click hands the menu back to the pointer
		else
			keyFocus = mc2::menufocus::navigate( items, keyFocus, key );
		if ( keyFocus >= buttonCount || ( keyFocus >= 0 && !items[keyFocus].enabled ) )
			keyFocus = -1;
		// Claim every navigation key held this frame before any action can close the menu: the hotkey rows read the latch, so a Tab pressed in
		// the frame Enter resumes is still the menu's.
		for ( const gosEnum_KeyIndex k : { KEY_TAB, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_RETURN, KEY_SPACE } )
			mc2::menufocus::keyStaysOwned( k, true, gos_GetKeyStatus( k ) != KEY_FREE );
		const int act = mc2::menufocus::activation( keyFocus, gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED, gos_GetKeyStatus( KEY_SPACE ) == KEY_RELEASED );
		if ( keyFocus >= 0 && buttons[keyFocus].state != ControlButton::PRESSED )
			buttons[keyFocus].makeAmbiguous( true );
		if ( act >= 0 )
			handleClick( buttons[act].ID );
	}
	else
		keyFocus = -1;

	if ( currentTime == 0 )
	{
		currentTime = .0001f;
		currentPos = -(800 - PauseWindow::moveInfo[0].position) + (static_cast<float>(Environment.screenWidth));
		float delta = backgrounds[0].left - currentPos;

		for ( int i = 0; i < buttonCount; i++ )
		{
			for (auto & locationElem : buttons[i].location)
			{
				locationElem.x -= delta;
			}
		}

		for (int i = 0; i < staticCount; i++ )
		{
			for (auto & locationElem : statics[i].location)
			{
				locationElem.x -= delta;
			}
		}

	
		for (auto & background : backgrounds)
		{
			float dif = background.right - background.left;
			background.left = .5 + currentPos;
			background.right = .5 + currentPos + dif;
		}

		
	}

	const std::string& campaignName = LogisticsData::instance->getCampaignName();
	char campName[1024];
	_splitpath(campaignName.c_str(),nullptr,nullptr,campName,nullptr);
	if ( MPlayer || 
		LogisticsData::instance->startedAsSolo() ||
		!S_stricmp( campName, "tutorial" ) )
	{
		if (auto* b = buttonById(SAVE)) b->disable( true );
		if (auto* b = buttonById(LOAD)) b->disable( true );
	}
	if ( MPlayer )
	{
		if (auto* b = buttonById(OPTIONS)) b->disable( true );
	}
	
}

// PAUSE-IMGUI-SLICE-1: gate + ImGui pause page. Default OFF -> legacy sprite
// panel, byte-identical. When on, render() delegates to renderImGui(); the
// button side-effects reuse handleClick() so save/load/options/abort/exit/
// return/objectives behave exactly as the legacy panel.
bool PauseWindow::imguiPauseEnabled()
{
	static const bool s_on = false;
	return s_on;
}

bool PauseWindow::renderImGui()
{
	if ( !currentTime )
		return true;   // paused but pre-init: legacy also draws nothing yet

	// PAUSE-IMGUI-SLICE-2: one-time load of the offline-reconstructed legacy
	// pause frame (baked by tools/ui_art_reconstruct.py --panel Pause into
	// data/art/gui/mc2_pause_frame.png; FULL 800x600 authored canvas). This fn
	// only runs under MC2_UI_IMGUI_PAUSE, so the gate-OFF legacy path never
	// touches the texture manager here.
	// OBJ-IMGUI-SLICE-1 lesson (field-confirmed 2026-07-18: font-atlas garbage
	// in the frame rect after other UI churned the texture cache): pin
	// (nFlush=0x1) — an unpinned texture that never draws through the legacy
	// quad path gets cached out mid-mission and its GL name recycled — and
	// re-resolve the GL name every frame.
	static DWORD s_frameMcH = 0;
	static bool s_frameTried = false;
	if ( !s_frameTried )
	{
		s_frameTried = true;
		s_frameMcH = mc2::textures::load(
			"data\\art\\gui\\mc2_pause_frame.png", gos_Texture_Alpha, 0, 0, 0x1 );
	}
	uint64_t s_frameGlTex = 0;
	if ( s_frameMcH )
	{
		DWORD gosID = mc2::textures::sourceId( s_frameMcH );
		if ( gosID && gosID != 0xffffffff )
			s_frameGlTex = gos_GetUiTextureId( gosID );
	}

	// POLISH-IMGUI-SLICE-1 note: a PRESSED-state bake was evaluated (fit
	// UPressed/VPressed — PauseButton0 (0,22) vs normal (0,0)) but the two
	// crops are PIXEL-IDENTICAL in the shipped MCUI_Universal1 atlas, so the
	// legacy pressed feedback is entirely the label color (fit TextPressed
	// 0xffffffff via textColors[PRESSED]) — handled in the button loop below.

	// Panel authored rect from buttonLayout800.fit Pause statics bbox:
	// origin (638,86) size 162x239 in the 800x600 design space. Map into the
	// 16:9 HUD canvas box so it tracks the same aspect anchor as the HUD chrome.
	int bx = 0, by = 0, bw = 0, bh = 0;
	if ( !gos_ComputeHudCanvasBox( Environment.drawableWidth, Environment.drawableHeight,
			&bx, &by, &bw, &bh ) )
	{ bx = 0; by = 0; bw = Environment.drawableWidth; bh = Environment.drawableHeight; }
	const float sx = static_cast<float>(bw) / 800.0f;
	const float sy = static_cast<float>(bh) / 600.0f;
	const float px = bx + 638.0f * sx;
	const float py = by +  86.0f * sy;
	const float pw = 162.0f * sx;
	const float ph = 239.0f * sy;

	// authored (800x600) -> display-pixel mapping (same anchor as px/py above)
	auto AX = [&]( float ax ){ return bx + ax * sx; };
	auto AY = [&]( float ay ){ return by + ay * sy; };

	ImGui::SetNextWindowPos( ImVec2( px, py ) );
	ImGui::SetNextWindowSize( ImVec2( pw, ph ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
	ImGui::Begin( "##mc2_pause", nullptr,
		ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
		ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav );   // baked frame supplies the chrome

	ImDrawList* dl = ImGui::GetWindowDrawList();

	// Black backing behind the frame — the legacy PauseBackRect (661,91..795,304)
	// is drawn 0xff000000. Fills the header gap + slot interiors so any
	// transparent parts of the baked PNG read black like the legacy panel.
	dl->AddRectFilled( ImVec2( AX(661.0f), AY(91.0f) ), ImVec2( AX(795.0f), AY(304.0f) ),
		IM_COL32( 0, 0, 0, 255 ) );

	// Baked legacy frame: hazard-stripe border + blue metal + 7 blue button
	// slots. FULL 800x600 PNG -> sample the authored panel sub-rect
	// (638,86)..(800,325).
	if ( s_frameGlTex )
	{
		ImVec2 uv0( 638.0f / 800.0f, 86.0f / 600.0f );
		ImVec2 uv1( 800.0f / 800.0f, 325.0f / 600.0f );
		dl->AddImage( static_cast<ImTextureID>(static_cast<intptr_t>(s_frameGlTex)),
			ImVec2( px, py ), ImVec2( px + pw, py + ph ), uv0, uv1 );
	}

	// Header "GAME PAUSED" centered in the authored header rect (661,91..795,115),
	// legacy header font color 0xff5c96c2. FONT-IMGUI-SLICE-1: drawn with the
	// legacy bitmap headerFont (IDS_PAUSEDFONT_800) via HudFont; centering
	// mirrors the legacy WrapType-3 math (advance-sum width, lineSkip height)
	// in authored pixels, then maps through the canvas anchor.
	char header[256];
	cLoadString( IDS_GAMEPAUSED, header, 256 );
	{
		HGOSFONT3D hf = headerFont.getTempHandle();
		const ImVec2 tsA = HudFont::Measure( hf, header, 1.0f, 1.0f );
		const float hxA = 661.0f + ( ( 795.0f - 661.0f ) - tsA.x ) * 0.5f;
		const float hyA =  91.0f + ( ( 115.0f -  91.0f ) - tsA.y ) * 0.5f;
		HudFont::Draw( dl, hf, AX( hxA ), AY( hyA ),
			IM_COL32( 0x5C, 0x96, 0xC2, 255 ), header, sx, sy );
	}

	// Buttons over the baked slots. Authored slot0 (664,116,128,22), 27px Y step
	// (PauseButton0..6). Invisible hit-rects reuse handleClick(); labels centered.
	struct PB { int id; const char* label; };
	static const PB kButtons[] = {
		{ OBJECTIVES, "OBJECTIVES" }, { SAVE, "QUICK SAVE" }, { LOAD, "QUICK LOAD" },
		{ OPTIONS, "OPTIONS" }, { RESTART, "ABORT MISSION" }, { EXIT, "EXIT GAME" },
		{ RETURN, "RETURN TO GAME" },
	};
	for ( int i = 0; i < 7; i++ )
	{
		const PB& b = kButtons[i];
		const float s0x = AX( 664.0f );
		const float s0y = AY( 116.0f + i * 27.0f );
		const float sw  = 128.0f * sx;
		const float sh  =  22.0f * sy;
		const bool enabled = ( b.id < buttonCount ) ? buttons[b.id].isEnabled() : true;

		ImGui::SetCursorScreenPos( ImVec2( s0x, s0y ) );
		const bool clicked = ImGui::InvisibleButton( b.label, ImVec2( sw, sh ) );
		const bool hovered = enabled && ImGui::IsItemHovered();
		// POLISH-IMGUI-SLICE-1: while the mouse is down the legacy panel is in
		// state PRESSED. The pressed BITMAP is pixel-identical to normal in the
		// shipped atlas (see note above), so the visible legacy feedback is the
		// label color (fit TextPressed via textColors[PRESSED]) — mapped in the
		// state logic below.
		const bool heldNow = enabled && ImGui::IsItemActive();
		if ( enabled && clicked )
			handleClick( b.id );

		// hover tint over the slot (legacy highlights the pressed/hover slot);
		// skip while held (legacy pressed state shows no hover highlight).
		if ( hovered && !heldNow )
			dl->AddRectFilled( ImVec2( s0x, s0y ), ImVec2( s0x + sw, s0y + sh ),
				IM_COL32( 0x5C, 0x96, 0xC2, 48 ) );

		// FONT-IMGUI-SLICE-1: label text + font + state colors from the SAME
		// ButtonData the legacy ControlButton::render uses (localized textID
		// string, bitmap textFont, fit-loaded textColors[state]); centering
		// mirrors the legacy math — X by advance-sum width (WrapType 2), Y by
		// visual ink bounds — in authored pixels.
		char label[256];
		label[0] = 0;
		HGOSFONT3D bf = nullptr;
		ImU32 col = enabled
			? ( hovered ? IM_COL32( 0xC8, 0xE6, 0xFF, 255 ) : IM_COL32( 0x5C, 0x96, 0xC2, 255 ) )
			: IM_COL32( 0x7B, 0x7B, 0x7B, 255 );
		if ( b.id < buttonCount && buttons[b.id].data )
		{
			ButtonData* bd = buttons[b.id].data;
			if ( bd->textID )
				cLoadString( bd->textID, label, 256 );
			bf = bd->textFont.getTempHandle();
			// POLISH-IMGUI-SLICE-1: held -> PRESSED (fit TextPressed, white),
			// matching legacy ControlButton::render's textColors[state].
			const int state = !enabled ? ControlButton::DISABLED
				: ( heldNow ? ControlButton::PRESSED
				: ( hovered ? ControlButton::AMBIGUOUS : buttons[b.id].state ) );
			const unsigned long argb = static_cast<unsigned long>(bd->textColors[
				( state >= 0 && state < 4 ) ? state : 0 ]);
			col = IM_COL32( (argb >> 16) & 0xff, (argb >> 8) & 0xff,
				argb & 0xff, 255 );
		}
		if ( !label[0] )
			strcpy( label, b.label );

		const float slotXA = 664.0f;
		const float slotYA = 116.0f + i * 27.0f;
		const ImVec2 tsA = HudFont::Measure( bf, label, 1.0f, 1.0f );
		float lyA = slotYA + ( 22.0f - tsA.y ) * 0.5f;
		if ( bf )
		{
			DWORD visW; int visTop, visBot;
			gos_TextSetAttributes( bf, 0, 1.0f, true, true, false, false, 2 );
			gos_TextVisualBounds( &visW, &visTop, &visBot, label );
			lyA = slotYA + 11.0f - static_cast<float>(( ( visTop + visBot + 1 ) / 2 ));
		}
		HudFont::Draw( dl, bf,
			AX( slotXA + ( 128.0f - tsA.x ) * 0.5f ), AY( lyA ),
			col, label, sx, sy );
	}

	ImGui::End();
	ImGui::PopStyleVar( 1 );   // WindowPadding

	// PAUSE-IMGUI-SLICE-3: ABORT/EXIT confirm dialogs as ImGui with the legacy
	// look (baked mcl_dialog frame + legacy bitmap fonts). Drawn AFTER the
	// pause window so it sits on top.
	if ( bPromptToQuit || bPromptToAbort || bPromptToLoad )
		renderImGuiConfirm();
	return true;
}

// PAUSE-IMGUI-SLICE-3: the LogisticsOKDialog (mcl_dialog.fit) recreated as an
// ImGui window. Chrome = offline-reconstructed frame (tools/ui_art_reconstruct.py
// on mcl_dialog.fit statics+buttons -> data/art/gui/mc2_dialog_frame.png, FULL
// 800x600 authored canvas; repo copy data/ui_reconstructed/dialog_frame.png).
// Layout constants below are the authored mcl_dialog.fit values; the enter/exit
// slide + screen dim replay the live legacy anims (getEnterAnim/getExitAnim).
// YES/NO InvisibleButtons send the SAME handleMessage(status) the legacy aButtons
// send — update() reads getStatus() and runs the unchanged abort/quit code.
void PauseWindow::renderImGuiConfirm()
{
	LogisticsOKDialog* dlg = LogisticsOKDialog::instance();
	if ( !dlg )
		return;

	// Baked legacy dialog frame. OBJ-IMGUI-SLICE-1 lesson: pin (nFlush=0x1) —
	// an unpinned texture that never draws through the legacy quad path gets
	// cached out mid-mission — and re-resolve the GL name every frame.
	static DWORD s_dlgFrameMcH = 0;
	static bool s_dlgTried = false;
	if ( !s_dlgTried )
	{
		s_dlgTried = true;
		s_dlgFrameMcH = mc2::textures::load(
			"data\\art\\gui\\mc2_dialog_frame.png", gos_Texture_Alpha, 0, 0, 0x1 );
	}
	uint64_t dlgTex = 0;
	if ( s_dlgFrameMcH )
	{
		DWORD gosID = mc2::textures::sourceId( s_dlgFrameMcH );
		if ( gosID && gosID != 0xffffffff )
			dlgTex = gos_GetUiTextureId( gosID );
	}

	// POLISH-IMGUI-SLICE-1 note: a PRESSED-state bake was evaluated (fit
	// UPressed/VPressed (50,177) vs UNormal (50,118), mcl_dialog.fit) but the
	// two crops are PIXEL-IDENTICAL in the shipped mcl_dialog_3 atlas — the
	// legacy pressed feedback is entirely the TEXT color animation
	// (AnimateText=1 / AnimateBmp=0), replayed in the button loop below.

	// Dialog fonts (mcl_dialog.fit: buttons Font=27655 IDS_DIALOG_FONT,
	// Text0 Font=27656 IDS_DIALOG_TEXT_FONT).
	static aFont s_dlgBtnFont;
	static aFont s_dlgTextFont;
	static bool s_fontsInit = false;
	if ( !s_fontsInit )
	{
		s_fontsInit = true;
		s_dlgBtnFont.init( IDS_DIALOG_FONT );
		s_dlgTextFont.init( IDS_DIALOG_TEXT_FONT );
	}

	// Same authored->display anchor as the pause page (the legacy dialog draw
	// is HUD-scale-EXEMPT, so only the canvas remap applies).
	int bx = 0, by = 0, bw = 0, bh = 0;
	if ( !gos_ComputeHudCanvasBox( Environment.drawableWidth, Environment.drawableHeight,
			&bx, &by, &bw, &bh ) )
	{ bx = 0; by = 0; bw = Environment.drawableWidth; bh = Environment.drawableHeight; }
	const float sx = static_cast<float>(bw) / 800.0f;
	const float sy = static_cast<float>(bh) / 600.0f;

	// Live legacy anims: slide offset + screen-dim fade (LogisticsDialog::render).
	aAnimation& enterAnim = dlg->getEnterAnim();
	aAnimation& exitAnim  = dlg->getExitAnim();
	float xOffA = 0.f, yOffA = 0.f;
	unsigned long dim = 0x7f000000;
	if ( enterAnim.isAnimating() && !enterAnim.isDone() )
	{
		float endTime = enterAnim.getMaxTime();
		if ( endTime )
			dim = interpolateColor( 0x00000000, 0x7f000000, enterAnim.getCurrentTime() / endTime );
	}
	else if ( exitAnim.isAnimating() && !exitAnim.isDone() )
	{
		float endTime = exitAnim.getMaxTime();
		if ( endTime )
			dim = interpolateColor( 0x7f000000, 0x00000000, exitAnim.getCurrentTime() / endTime );
	}
	if ( enterAnim.isAnimating() )
	{
		xOffA = enterAnim.getXDelta();
		yOffA = enterAnim.getYDelta();
	}
	else if ( exitAnim.isAnimating() )
	{
		xOffA = exitAnim.getXDelta();
		yOffA = exitAnim.getYDelta();
	}

	auto AX = [&]( float ax ){ return bx + ( ax + xOffA ) * sx; };
	auto AY = [&]( float ay ){ return by + ( ay + yOffA ) * sy; };
	auto ARGB = []( unsigned long c ){
		return IM_COL32( (c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, (c >> 24) & 0xff ); };

	const float dispW = static_cast<float>(Environment.drawableWidth);
	const float dispH = static_cast<float>(Environment.drawableHeight);

	// Fullscreen modal window: hosts the dim, the dialog, and the buttons; being
	// fullscreen it also keeps clicks from reaching the pause-menu buttons under
	// the dim (the legacy quirk let those through — intentional modal fix).
	ImGui::SetNextWindowPos( ImVec2( 0.f, 0.f ) );
	ImGui::SetNextWindowSize( ImVec2( dispW, dispH ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
	ImGui::Begin( "##mc2_pause_confirm", nullptr,
		ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
		ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav );

	ImDrawList* dl = ImGui::GetWindowDrawList();

	// Screen dim (legacy: full-screen 0x7f000000, anim-faded).
	dl->AddRectFilled( ImVec2( 0.f, 0.f ), ImVec2( dispW, dispH ), ARGB( dim ) );

	// Legacy draw order (LogisticsScreen::render(x,y)): opaque rects -> statics
	// -> outline rects -> buttons -> texts.
	// Rect0: black backing behind the text area (237,256, 326x93).
	dl->AddRectFilled( ImVec2( AX(237.f), AY(256.f) ), ImVec2( AX(563.f), AY(349.f) ),
		IM_COL32( 0, 0, 0, 255 ) );

	// Baked frame (statics + NORMAL-state button bitmaps): authored bbox
	// (187,0)..(613,467) sampled from the FULL 800x600 canvas PNG.
	if ( dlgTex )
	{
		ImVec2 uv0( 187.0f / 800.0f,   0.0f / 600.0f );
		ImVec2 uv1( 613.0f / 800.0f, 467.0f / 600.0f );
		dl->AddImage( static_cast<ImTextureID>(static_cast<intptr_t>(dlgTex)),
			ImVec2( AX(187.f), AY(0.f) ), ImVec2( AX(613.f), AY(467.f) ), uv0, uv1 );
	}

	// Rect1: outline around the text area (247,266, 305x72, color 0xff43311c).
	const float lineTh = ( sx + sy ) * 0.5f;
	dl->AddRect( ImVec2( AX(247.f), AY(266.f) ), ImVec2( AX(552.f), AY(338.f) ),
		ARGB( 0xff43311c ), 0.f, 0, lineTh );

	const bool enterDone = enterAnim.isDone();
	const bool running = ( dlg->getStatus() == LogisticsScreen::RUNNING );

	// YES/NO buttons (fit Button1/Button0). Bitmaps are baked (pressed crop is
	// pixel-identical — see note above); live parts = InvisibleButton hit-rect
	// (full 128x59 bitmap rect), centered label + TextOutline rect at the fit
	// textRect, legacy text-color ANIMS (POLISH-IMGUI-SLICE-1) below.
	struct DB { float x; const char* imId; int strID; long status; };
	static const DB kDlgButtons[2] = {
		{ 237.f, "##dlgNO",  IDS_DIALOG_NO,  static_cast<long>(LogisticsScreen::NO)  },
		{ 435.f, "##dlgYES", IDS_DIALOG_YES, static_cast<long>(LogisticsScreen::YES) },
	};
	// POLISH-IMGUI-SLICE-1: legacy hover/pressed label-color animation.
	// mcl_dialog.fit buttons carry AnimateText=1 / AnimateBmp=0 plus per-state
	// color animations (install data/defs/ui/legacy/game/mcl_dialog.fit):
	//   Highlight (loops): 0.0 -> 0xffffffff, 0.4 -> 0xff5C96C2, 0.75 -> 0xffffffff
	//   Pressed (one-shot): 0.0 -> 0xffffffff, 0.5 -> 0xff5C96C2
	// aAnimButton drives data.textColors[state] from aAnimation::getColor
	// (gui/aanim.cpp: wrap time by the last keyframe when looping, then linear
	// interpolateColor per segment — mclib/utilities.cpp); the anim restarts
	// when the hover begins (gui/abutton.cpp: highlightData.begin() on entry).
	// The outline rect uses the same textColors[state], so it pulses too.
	static std::array<float, 2> s_hoverT = { -1.f, -1.f };
	static std::array<float, 2> s_pressT = { -1.f, -1.f };
	auto animColor = []( float t, float tMid, float tEnd, unsigned long cEnds,
			unsigned long cMid, bool loops ) -> unsigned long {
		if ( t > tEnd )
		{
			if ( !loops || tEnd <= 0.f )
				return cMid;   // one-shot: hold the last keyframe color
			t -= static_cast<float>(static_cast<long>(( t / tEnd ))) * tEnd;   // aAnimation::getColor wrap
		}
		if ( t <= tMid || tEnd - tMid <= 0.f )
			return static_cast<unsigned long>(interpolateColor( static_cast<long>(cEnds), static_cast<long>(cMid),
				tMid > 0.f ? t / tMid : 1.f ));
		return static_cast<unsigned long>(interpolateColor( static_cast<long>(cMid), static_cast<long>(cEnds),
			( t - tMid ) / ( tEnd - tMid ) ));
	};

	HGOSFONT3D bf = s_dlgBtnFont.getTempHandle();
	for ( int i = 0; i < 2; i++ )
	{
		const DB& b = kDlgButtons[i];
		ImGui::SetCursorScreenPos( ImVec2( AX(b.x), AY(367.f) ) );
		const bool clicked = ImGui::InvisibleButton( b.imId, ImVec2( 128.f * sx, 59.f * sy ) );
		const bool hovered = ImGui::IsItemHovered();
		const bool held = ImGui::IsItemActive();   // mouse down on the button
		if ( enterDone && running && clicked )
			dlg->handleMessage( aMSG_LEFTMOUSEDOWN, static_cast<unsigned long>(b.status) );

		// advance/restart the state anims (mirrors aAnimButton::update():
		// begin on entry, update by frameLength while active)
		s_hoverT[i] = hovered ? ( s_hoverT[i] < 0.f ? 0.f : s_hoverT[i] + frameLength ) : -1.f;
		s_pressT[i] = held    ? ( s_pressT[i] < 0.f ? 0.f : s_pressT[i] + frameLength ) : -1.f;

		char label[64];
		label[0] = 0;
		cLoadString( b.strID, label, 64 );
		// legacy state precedence (aAnimButton::render): pressed > highlight >
		// normal (NormalColor is constant 0xff005392)
		unsigned long argb = 0xff005392;
		if ( held )
			argb = animColor( s_pressT[i], 0.5f, 0.5f, 0xffffffff, 0xff5C96C2, false );
		else if ( hovered )
			argb = animColor( s_hoverT[i], 0.4f, 0.75f, 0xffffffff, 0xff5C96C2, true );

		// textRect: (x+14, 381) 100x30 — label centered like the legacy aButton
		// (align 2 horizontally, visual-ink bounds vertically); TextOutline=TRUE
		// draws an empty rect around the textRect in the text color.
		const float trL = b.x + 14.f, trT = 381.f, trR = trL + 100.f, trB = trT + 30.f;
		float lyA = trT + 15.f;
		if ( bf )
		{
			DWORD visW; int visTop, visBot;
			gos_TextSetAttributes( bf, 0, 1.0f, true, true, false, false, 2 );
			gos_TextVisualBounds( &visW, &visTop, &visBot, label );
			lyA = ( trT + trB ) * 0.5f - static_cast<float>(( ( visTop + visBot + 1 ) / 2 ));
		}
		const ImVec2 tsA = HudFont::Measure( bf, label, 1.0f, 1.0f );
		HudFont::Draw( dl, bf, AX( trL + ( 100.f - tsA.x ) * 0.5f ), AY( lyA ),
			ARGB( argb ), label, sx, sy );
		dl->AddRect( ImVec2( AX(trL), AY(trT) ), ImVec2( AX(trR), AY(trB) ),
			ARGB( argb ), 0.f, 0, lineTh );
	}

	// Prompt text (fit Text0: rect 247,266 306x73, font 27656, color 0xffc66600,
	// Alignment=3 -> block centered in the rect). String IDs are the ones
	// handleClick() passed to setText().
	{
		char prompt[256];
		prompt[0] = 0;
		if ( bPromptToLoad )
			std::snprintf( prompt, sizeof( prompt ), "Load the quick save? Everything since then is lost." );
		else if ( bPromptToQuit )
			std::snprintf( prompt, sizeof( prompt ), "Quit? Everything since the last save is lost." );
		else
			cLoadString( IDS_DIALOG_ABORT_PROMPT, prompt, 256 );
		HudFont::DrawWrappedCentered( dl, s_dlgTextFont.getTempHandle(),
			AX(247.f), AY(266.f), AX(553.f), AY(339.f),
			ARGB( 0xffc66600 ), prompt, sx, sy );
	}

	// Legacy click-outside-cancels (LogisticsDialog::update): a left-release
	// outside the dialog panel = NO, only once the enter anim is done.
	if ( enterDone && running && ImGui::IsMouseReleased( 0 ) )
	{
		const ImVec2 mp = ImGui::GetMousePos();
		if ( mp.x < AX(187.f) || mp.x > AX(613.f) || mp.y < AY(0.f) || mp.y > AY(467.f) )
			dlg->handleMessage( aMSG_LEFTMOUSEDOWN, LogisticsScreen::NO );
	}

	ImGui::End();
	ImGui::PopStyleVar( 1 );   // WindowPadding
}

void PauseWindow::render()
{
	// PAUSE-IMGUI-SLICE-1: ImGui page when gated on (buttons reuse handleClick).
	if ( imguiPauseEnabled() )
	{
		renderImGui();
		return;
	}
	if ( !currentTime )
		return;

	// Panel draws hang off the visible right edge; the confirm dialog below stays centred in the canvas.
	gos_SetHudPostOffset( pausePanelRightShiftFx(), 0.0f );
	drawRect( backgrounds[0], 0xff000000 );
	drawRect( backgrounds[1], 0xff000000 );

	char shift[32], control[32], alt[32];
	cLoadString( IDS_SHIFT, shift, 31 );
	cLoadString( IDS_CONTROL, control, 31 );
	cLoadString( IDS_ALT, alt, 31 );
	auto keyText = [&]( long key )
	{
		std::string s;
		if ( key & kPauseBindShift ) { s += shift; s += '+'; }
		if ( key & kPauseBindCtrl ) { s += control; s += '+'; }
		if ( key & kPauseBindAlt ) { s += alt; s += '+'; }
		const char* name = gos_DescribeKey( ( key & 0x000fffff ) << 8 );
		name = name ? name : "?";
		s += std::string( name ) == "Escape" ? "ESC" : name;
		return s;
	};
	const auto* cmds = MissionInterfaceManager::getCommands();
	const MissionInterfaceManager::COMMAND objectiveCmd = static_cast<MissionInterfaceManager::COMMAND>( &MissionInterfaceManager::showObjectives );
	const MissionInterfaceManager::COMMAND pauseCmd = &MissionInterfaceManager::togglePause;
	long objectiveKey = 0, returnKey = 0;
	for ( int i = 0; i < MAX_COMMAND; ++i )
	{
		if ( cmds[i].function == objectiveCmd )
			objectiveKey = cmds[i].key;
		else if ( cmds[i].function == pauseCmd && cmds[i].hotKeyDescriptionText != -1 )
			returnKey = cmds[i].key;
	}
	std::string hints[7];
	if ( objectiveKey ) hints[OBJECTIVES] = " (" + keyText( objectiveKey ) + ")";
	if ( returnKey ) hints[RETURN] = " (" + keyText( returnKey ) + ")";
	hints[OPTIONS] = " (" + std::string( control ) + "+O)";
	for ( int i = 0; i < buttonCount; i++ )
	{
		ButtonData* bd = buttons[i].data;
		const int id = buttons[i].ID;
		const char* hint = ( id >= 0 && id < 7 ) ? hints[id].c_str() : "";
		if ( !bd || !bd->textID || !hint[0] )
		{
			buttons[i].render();
			continue;
		}
		char base[256] = {}, label[256] = {};
		cLoadString( bd->textID, base, sizeof( base ) );
		std::snprintf( label, sizeof( label ), "%s%s", base, hint );
		{
			// a key hint that would not fit the button is left off
			gos_TextSetAttributes( bd->textFont.getTempHandle(), 0, bd->textFont.getSize(), true, true, false, false, 2 );
			DWORD fitWidth; int fitTop, fitBot;
			gos_TextVisualBounds( &fitWidth, &fitTop, &fitBot, label );
			if ( static_cast<float>( fitWidth ) > buttons[i].location[2].x - buttons[i].location[0].x - 8.f )
			{
				buttons[i].render();
				continue;
			}
		}
		const long textID = bd->textID;
		bd->textID = 0;
		buttons[i].render();
		bd->textID = textID;
		if ( buttons[i].state != ControlButton::HIDDEN )
		{
			const unsigned long color = bd->textColors[buttons[i].state];
			gos_TextSetAttributes( bd->textFont.getTempHandle(), color, bd->textFont.getSize(), true, true, false, false, 2 );
			DWORD width; int visTop, visBot;
			gos_TextVisualBounds( &width, &visTop, &visBot, label );
			bd->textFont.render( label, buttons[i].location[0].x,
				( buttons[i].location[0].y + buttons[i].location[2].y ) / 2 - ( visTop + visBot + 1 ) / 2,
				buttons[i].location[2].x - buttons[i].location[0].x,
				buttons[i].location[2].y - buttons[i].location[0].y,
				color, 0, 2 );
		}
	}

	for (int i = 0; i < staticCount; i++ )
	{
		statics[i].render();
	}	


	char buffer[256];
	cLoadString( IDS_GAMEPAUSED, buffer, 256 );
	headerFont.render( buffer, backgrounds[1].left, backgrounds[1].top, 
		backgrounds[1].right - backgrounds[1].left,
		backgrounds[1].bottom - backgrounds[1].top,
		0xff5c96c2, 0, 3 );
	gos_SetHudPostOffset( 0.0f, 0.0f );

	if ( bPromptToQuit || bPromptToAbort || bPromptToLoad )
	{
		LogisticsOKDialog::instance()->render();
	}


}

void PauseWindow::init( FitIniFile& file )
{
	buttonCount = staticCount = 0;
	backgrounds[0] = backgrounds[1] = {};
	if (NO_ERR == file.seekBlock( "PauseWindow" ))
	{
		file.readIdLong( "ButtonCount", buttonCount );
		file.readIdLong( "staticCount", staticCount );
	}
	else
		mc2::fmt::print_err("[PAUSE_LAYOUT] file={} missing PauseWindow\n", mc2::fmt::safe(file.getFilename()));
	if (buttonCount < 0 || staticCount < 0)
		mc2::fmt::print_err("[PAUSE_LAYOUT] file={} negative count\n", mc2::fmt::safe(file.getFilename()));
	if (buttonCount < 0) buttonCount = 0;
	if (staticCount < 0) staticCount = 0;
	if (buttonCount > 64) buttonCount = 64;
	if (staticCount > 64) staticCount = 64;

	if ( buttons )
		buttons.reset();

	if ( buttonData )
		buttonData.reset();

	if ( statics )
		statics.reset();

	buttonData = nullptr;
	buttons = nullptr;
	statics = nullptr;
		

	if ( buttonCount )
	{
		buttons = std::make_unique_for_overwrite<ControlButton[]>(buttonCount);
		buttonData = std::make_unique_for_overwrite<ButtonData[]>(buttonCount);
		font.init( IDS_PAUSEBUTTON800 );
		headerFont.init( IDS_PAUSEDFONT_800 );
		
		ControlButton::initButtons( file, buttonCount, buttons.get(), buttonData.get(), "PauseButton", &font );

		for ( int i = 0; i < buttonCount; i++ )
		{
			buttons[i].move( 0, -ControlGui::hiResOffsetY );
		}
	}

	ControlButton* firstPause = buttonById(OBJECTIVES);
	ControlButton* lastPause = buttonById(RETURN);
	if ( firstPause && lastPause && firstPause->location[0].y < lastPause->location[2].y )
	{
		const float h = firstPause->location[2].y - firstPause->location[0].y;
		const float gaps = lastPause->location[2].y - firstPause->location[0].y - 7.f * h;
		const float wide = 12.f, narrow = gaps > 2.f * wide ? ( gaps - 2.f * wide ) * 0.25f : gaps / 6.f;
		float y = firstPause->location[0].y;
		for ( int id = OBJECTIVES; id <= RETURN; ++id )
		{
			ControlButton* b = buttonById( id );
			if ( !b )
				continue;
			b->move( 0, y - b->location[0].y );
			y += h + ( ( id == OPTIONS || id == EXIT ) ? wide : narrow );
		}
	}

	for (int id = OBJECTIVES; id <= RETURN; ++id)
		if (!buttonById(id))
			mc2::fmt::print_err("[PAUSE_LAYOUT] file={} missing button ID={}\n", mc2::fmt::safe(file.getFilename()), id);

	if ( staticCount )
	{
		statics = std::make_unique_for_overwrite<StaticInfo[]>(staticCount);
		char buffer[256];
		for ( int i = 0; i < staticCount; i++ )
		{
			mc2::fmt::to_buf(buffer, "PauseStatic{:d}", mc2::fmt::as_i32(i));
			statics[i].init( file, buffer, ControlGui::hiResOffsetX, 0);
		}
	}

	if ( NO_ERR == file.seekBlock( "PauseBackRect" ) )
	{
		file.readIdLong( "left", backgrounds[0].left );
		file.readIdLong( "right", backgrounds[0].right );
		file.readIdLong( "top", backgrounds[0].top );
		file.readIdLong( "bottom", backgrounds[0].bottom );

		backgrounds[0].left += ControlGui::hiResOffsetX;
		backgrounds[0].right += ControlGui::hiResOffsetX;
//		backgrounds[0].top += ControlGui::hiResOffsetY;
//		backgrounds[0].bottom += ControlGui::hiResOffsetY;
	}

	if ( NO_ERR == file.seekBlock( "PauseText" ) )
	{
		file.readIdLong( "left", backgrounds[1].left );
		file.readIdLong( "right", backgrounds[1].right );
		file.readIdLong( "top", backgrounds[1].top );
		file.readIdLong( "bottom", backgrounds[1].bottom );

		backgrounds[1].left += ControlGui::hiResOffsetX;
		backgrounds[1].right += ControlGui::hiResOffsetX;
//		backgrounds[1].top += ControlGui::hiResOffsetY;
//		backgrounds[1].bottom += ControlGui::hiResOffsetY;
	}


}

ControlButton* PauseWindow::buttonById(int id)
{
	for (int i = 0; i < buttonCount; ++i)
		if (buttons[i].ID == id)
			return &buttons[i];
	return nullptr;
}

void PauseWindow::handleClick( int id )
{
	ControlButton* clicked = buttonById(id);
	if (!clicked) return;
	ControlButton* objectives = buttonById(OBJECTIVES);
	int sound = LOG_SELECT;
	switch ( id )
	{
	case OBJECTIVES:
		if ( clicked->state == ControlButton::PRESSED )
		{
			ControlGui::instance->startObjectives( 0 );		
			objectives->press( 0 );
			objectivesAlreadyOn = 0;
		}
		else
		{
			ControlGui::instance->startObjectives( 1 );		
			objectives->press( 1 );
		}
		break;
	case SAVE:
		if (!MPlayer && !LogisticsData::instance->startedAsSolo())
			saveInMissionSave = true;
		else
			sound = INVALID_GUI;
		break;
	case LOAD:
		if (!MPlayer && !LogisticsData::instance->startedAsSolo())
		{
			bPromptToLoad = true;
			LogisticsOKDialog::instance()->setText( IDS_DIALOG_QUIT_PROMPT,
					IDS_DIALOG_NO, IDS_DIALOG_YES );
			LogisticsOKDialog::instance()->setText( "Load the quick save? Everything since then is lost." );
			LogisticsOKDialog::instance()->begin();
			sound = LOG_MAINMENUBUTTON;
		}
		else
			sound = INVALID_GUI;
		break;
	case RESTART:
	{
		bPromptToAbort = true;
		const char* prompt = MPlayer
			? "Abort? You leave the network game."
			: LogisticsData::instance->startedAsSolo()
				? "Abort? You lose all progress in this solo mission."
				: "Abort? The mission is lost and pays nothing.";
		auto* dialog = LogisticsOKDialog::instance();
		dialog->setText( prompt, "KEEP PLAYING", "ABORT MISSION" );
		dialog->begin();
		dialog->enterCancels = true;
		sound = LOG_MAINMENUBUTTON;
		break;
	}
	case EXIT:
		// i suppose I should put a do you really mean it dialog here
		bPromptToQuit = true;
		LogisticsOKDialog::instance()->setText( IDS_DIALOG_QUIT_PROMPT,
					IDS_DIALOG_NO, IDS_DIALOG_YES );				
		LogisticsOKDialog::instance()->setText( "Quit? Everything since the last save is lost." );
		LogisticsOKDialog::instance()->begin();
		sound = LOG_MAINMENUBUTTON;
		break;
	case OPTIONS:
		if (!MPlayer)
		{
			sound = LOG_CLICKONBUTTON;
			bInvokeOptionsScreenFlag = true;
		}
		else
		{
			sound = INVALID_GUI;
		}
		break;
	case RETURN:
		MissionInterfaceManager::instance()->togglePause();
		if ( objectives && (objectives->state & ControlButton::PRESSED) && !objectivesAlreadyOn )
		{
			ControlGui::instance->startObjectives( 0 );		
			objectives->press( 0 );
		}
	
		break;
	}

	soundSystem->playDigitalSample( sound );
}

bool PauseWindow::inRect( int mouseX, int mouseY )
{
	mouseX -= static_cast<int>( pausePanelRightShiftHudX() );   // mouse is in hud-inverse space; the panel draws shifted right
	return ( mouseX >= backgrounds[0].left && mouseX <= backgrounds[0].right &&
		 mouseY >= backgrounds[0].top && mouseY <= backgrounds[0].bottom );

}

void PauseWindow::end()
{
	ControlButton* objectives = buttonById(OBJECTIVES);
	currentTime = 5.f;
	if ( objectives && (objectives->state & ControlButton::PRESSED) && !objectivesAlreadyOn )
	{
		ControlGui::instance->startObjectives( 0 );		
		objectives->press( 0 );
	}
}

void PauseWindow::begin(bool objectivesOn)
{
	currentTime = 0.f;
	objectivesAlreadyOn = objectivesOn;
	if (auto* objectives = buttonById(OBJECTIVES))
		objectives->press(objectivesOn);
}
//*************************************************************************************************
// end of file ( PauseWindow.cpp )
