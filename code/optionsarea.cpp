#include "imgui.h"
#include "imgui_internal.h"   // SetWindowHitTestHole (before the engine headers: they define Min / Max macros)
#include <memory>
#include "../GuiRuntime/GuiWindowPolicy.h"
#include "Gates/preferences_legacy.h"
#define OPTIONSAREA_CPP
/*************************************************************************************************\
OptionsArea.cpp			: Implementation of the OptionsArea component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"optionsarea.h"
#include "platform_str.h"   // S_stricmp
#include "menu_focus.h"   // ACCESS-10: one focus owner
#include "RenderCore/DisplayFit.h"
#include "../GameOS/gameos/present_surface_policy.h"   // modeListCount
#include "../GameOS/gameos/early_cfg.h"   // effectivePick
#include <vector>
#include "Gates/gate.h"
#include "model_override_registry.h"
#include "Gates/gate_cold.h"   // str<>()
#include "../GuiRuntime/GuiRuntime.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/AutoQuality.h"
#include "../GuiRuntime/GraphicsPanelLayout.h"
#include "../GameOS/gameos/gos_display_pick.h"   // the display names (Monitor picker)
#include "../GameOS/gameos/gos_gamepad.h"   // LB / RB change the tab
#include "Gates/gamepad_bindings.h"
#include "../GameOS/gameos/gos_joystick.h"
#include "autosave.h"
#include "file.h"
#include"prefs.h"
#include"inifile.h"
#include"userinput.h"
#include "../res/strings.res.h"
#include"prefs.h"
#include"missiongui.h"
#include "wasd_layout.h"
#include <array>
#include"gamecam.h"
#include <cmath>
#include <cstdlib>
#include "logisticsdata.h"
#include "net/runtime.h"
#include"logisticsdialog.h"
#include"gamesound.h"
#include"loadscreen.h"
#include "gos_crashbundle.h"
#include <stdio.h>
#include <stdlib.h>

#ifndef GAMESOUND_H
#include"gamesound.h"
#endif

// Env-gated lifecycle trace for the rebind-to-occupied-key crash. See
// memory/feedback_deploy_path.md and CLAUDE.md "Debug Instrumentation Rule".
// Default off; mirrors to crashbundle ring buffer so the last events survive
// a crash even when stdout has been redirected.
static const bool s_hkTrace = false;
#define HK_TRACE(fmt, ...) \
    do { \
        char _hkbuf[256]; \
        snprintf(_hkbuf, sizeof(_hkbuf), "[HOTKEY v1] " fmt, ##__VA_ARGS__); \
        if (s_hkTrace) { puts(_hkbuf); fflush(stdout); } \
        crashbundle_append(_hkbuf); \
    } while (0)

static bool bShadows = true;
static bool bDetailTexture = true;
static int objectDetail = 0;
static int difficulty = 0;
static bool bUnLimitedAmmo = false;
CPrefs prefs;
CPrefs originalSettings;

#include"mission.h"
#include "mc2fmt.h"
#include "imgui.h"
#include <algorithm>
#include "brain_execution_policy.h"
#include "game_rules.h"
#include <cctype>
#include <string>
#include <utility>
#include "screen_settle_capture.h"
#include "../gui/PlayerChrome.h"

// MC2 art under ImGui's own widgets: ImGui keeps hit testing, keys and scrolling, its frames are transparent on these pages and the shared
// painter (gui/PlayerChrome.h) draws the bezel, check, slider and drop-down first, on the window's own draw list so scrolling clips it.
namespace mcui
{
using mc2::chrome::Box;
using mc2::chrome::State;
constexpr ImU32 kBlue = IM_COL32(58, 143, 217, 255), kAmber = IM_COL32(255, 138, 13, 255), kWhite = IM_COL32_WHITE, kGrey = IM_COL32(130, 130, 130, 255);

static Box nextBox(float w, float h)
{
	const ImVec2 p = ImGui::GetCursorScreenPos();
	return {p.x, p.y, w > 0.f ? w : ImGui::CalcItemWidth(), h > 0.f ? h : ImGui::GetFrameHeight()};
}
static State stateOf(Box r, bool selected = false, bool off = false)
{
	const bool hot = !off && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h));
	return {hot, hot && ImGui::IsMouseDown(0), off, selected, false};
}
static ImU32 inkOf(State s) { return s.off ? kGrey : s.hot || s.down ? kWhite : s.selected ? kAmber : kBlue; }
static void focusMarks(Box r) { if (ImGui::GetIO().NavVisible && ImGui::IsItemFocused() && !ImGui::IsItemHovered()) mc2::chrome::corners(r, ImGui::GetWindowDrawList()); }

// A steel button with the label in the game's blue (white under the mouse, amber when it is the chosen one).
bool button(const char* label, ImVec2 size, bool selected, bool whiteWhenSelected)
{
	const float w = size.x > 0.f ? size.x : ImGui::CalcTextSize(label, nullptr, true).x + 2.f * ImGui::GetStyle().FramePadding.x;
	const Box r = nextBox(w, size.y);
	const State s = stateOf(r, selected);
	mc2::chrome::button(r, s, nullptr, 0.f, ImGui::GetWindowDrawList());
	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(whiteWhenSelected && selected && !s.off ? kWhite : inkOf(s)));
	const bool pressed = ImGui::Button(label, ImVec2(w, size.y));
	ImGui::PopStyleColor();
	focusMarks(r);
	return pressed;
}
static bool checkbox(const char* label, bool* v, bool off = false)
{
	const float h = ImGui::GetFrameHeight();
	const Box r{ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y, h, h};
	State s = stateOf(r, *v, off);
	const bool pressed = ImGui::Checkbox(label, v);
	s.selected = *v;
	mc2::chrome::check(r, s, false, ImGui::GetWindowDrawList());
	focusMarks(r);
	return pressed;
}
// The drop-down frame and arrow; the caller draws the preview text with preview() so it stays above the art.
static Box comboFrame(float w)
{
	const Box r = nextBox(w, 0.f);
	mc2::chrome::dropdown(r, stateOf(r), false, ImGui::GetWindowDrawList());
	return r;
}
static void preview(Box r, const char* text, ImDrawList* dl)
{
	dl->PushClipRect(ImVec2(r.x, r.y), ImVec2(r.x + r.w - r.h, r.y + r.h), true);
	dl->AddText(ImVec2(r.x + 6.f, r.y + (r.h - ImGui::GetFontSize()) * .5f), kAmber, text);
	dl->PopClipRect();
}
// True while the list is open; the list gets the steel window frame and the same face as the page.
static bool comboOpen(const char* id, const char* text, float w, ImFont* font)
{
	const Box r = comboFrame(w);
	ImDrawList* const page = ImGui::GetWindowDrawList();   // an open list makes its own window the current one
	ImGui::SetNextItemWidth(r.w);
	const bool open = ImGui::BeginCombo(id, "", ImGuiComboFlags_NoArrowButton);
	preview(r, text, page);
	if (!open)
		return false;
	ImGui::PushFont(font);
	const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
	mc2::chrome::panel({wp.x, wp.y, ws.x, ws.y}, ImGui::GetWindowDrawList());
	return true;
}
static void comboClose()
{
	ImGui::PopFont();
	ImGui::EndCombo();
}
// The value beside a slider as a small field: click it and type; the number counts while it is typed, so ACCEPT or another page never misses it.
// Enter ends the entry, Escape brings the old value back. The unit may be left out; a number outside the range goes to its end; "Auto" is the
// low end where the row has one; anything else keeps the old value. `most` is the text of the highest value: it names the unit while the row says Auto.
static int lastTypedFrame = -10;
bool typing() { return ImGui::GetCurrentContext() && ImGui::GetFrameCount() - lastTypedFrame <= 2; }   // through the frame that ends the entry
bool number(const char* id, float* v, float lo, float hi, const char* shown, float w, bool autoLow, const char* most)
{
	static char typed[32], opened[32];
	static ImGuiID owner = 0;
	static float before = 0.f;
	const ImGuiID self = ImGui::GetID(id);
	char text[32];
	std::snprintf(text, sizeof text, "%s", owner == self ? typed : shown);
	const Box r = nextBox(w, 0.f);
	mc2::chrome::edit(r, stateOf(r), ImGui::GetWindowDrawList());
	ImGui::SetNextItemWidth(r.w);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::min(ImGui::GetStyle().FramePadding.x, 6.f), ImGui::GetStyle().FramePadding.y));
	const bool edited = ImGui::InputText(id, text, sizeof text, ImGuiInputTextFlags_AutoSelectAll);
	ImGui::PopStyleVar();
	if (ImGui::IsItemActivated()) { before = *v; std::snprintf(opened, sizeof opened, "%s", shown); }
	if (ImGui::IsItemActive())
	{
		owner = self;
		std::snprintf(typed, sizeof typed, "%s", text);
		lastTypedFrame = ImGui::GetFrameCount();
	}
	else if (owner == self) owner = 0;
	if (!edited) return false;
	float n = before;
	if (std::strcmp(text, opened) != 0)   // Escape puts the opening text back
	{
		std::string_view t(text);
		const auto trim = [](std::string_view s) { while (!s.empty() && s.front() == ' ') s.remove_prefix(1); while (!s.empty() && s.back() == ' ') s.remove_suffix(1); return s; };
		t = trim(t);
		if (autoLow && S_stricmp(std::string(t).c_str(), "auto") == 0) n = lo;
		else
		{
			const std::string whole(t);
			char* end = nullptr;
			n = std::strtof(whole.c_str(), &end);
			const bool valid = end != whole.c_str() && std::isfinite(n);
			const std::string rest(trim(end));
			std::string_view unit(most ? most : opened);
			unit.remove_prefix(std::min(unit.find_first_not_of("+-.0123456789"), unit.size()));
			const bool known = rest.empty() || S_stricmp(rest.c_str(), std::string(trim(unit)).c_str()) == 0;
			n = valid && known ? std::clamp(n, lo, hi) : before;   // "75x" does not leave the 75 behind
		}
	}
	if (n == *v) return false;
	*v = n;
	return true;
}
bool keyboardOn(const char* id) { const ImGuiContext& g = *ImGui::GetCurrentContext(); return g.IO.NavVisible && g.NavId == ImGui::GetID(id); }
// A slider: black rail, the game's grip. `fmt` (a float printf format, may be null) is the value drawn centred on the rail.
bool slider(const char* id, float* v, float lo, float hi, const char* fmt)
{
	const Box r = nextBox(0.f, 0.f);
	const ImGuiStyle& st = ImGui::GetStyle();
	const float grip = std::max(st.GrabMinSize, r.h * .6f), cap = mc2::chrome::sliderEnd(r.h), usable = std::max(1.f, r.w - 2.f * cap - grip);
	// The ImGui item spans only the lit track (its grab travels 2 px inside it), so the drawn grip, the value and the mouse agree at both ends.
	ImGui::SetCursorScreenPos(ImVec2(r.x + cap - 2.f, r.y));
	ImGui::SetNextItemWidth(std::max(grip + 8.f, r.w - 2.f * cap + 4.f));
	ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, grip);
	const bool moved = ImGui::SliderFloat(id, v, lo, hi, "", ImGuiSliderFlags_AlwaysClamp);
	ImGui::PopStyleVar();
	if (ImGui::TempInputIsActive(ImGui::GetID(id)))
		lastTypedFrame = ImGui::GetFrameCount();
	const bool active = ImGui::IsItemActive(), focused = ImGui::IsItemFocused(), itemHot = ImGui::IsItemHovered();
	ImGui::SetCursorScreenPos(ImVec2(r.x, r.y));
	ImGui::Dummy(ImVec2(r.w, r.h));
	const float t = hi > lo ? std::clamp((*v - lo) / (hi - lo), 0.f, 1.f) : 0.f;
	State s = stateOf(r);
	s.down = active;
	ImDrawList* const dl = ImGui::GetWindowDrawList();
	mc2::chrome::slider(r, {r.x + cap + usable * t, r.y + r.h * .1f, grip, r.h * .8f}, s, dl);
	if (fmt && *fmt)
	{
		char text[32];
		std::snprintf(text, sizeof text, fmt, static_cast<double>(*v));
		const ImVec2 z = ImGui::CalcTextSize(text);
		dl->AddText(ImVec2(r.x + (r.w - z.x) * .5f, r.y + (r.h - z.y) * .5f), kWhite, text);
	}
	if (ImGui::GetIO().NavVisible && focused && !itemHot) mc2::chrome::corners(r, dl);
	return moved;
}
}

// "AI: STOCK", "AI: MAGIC ENHANCED", "AI: TECHBRAIN: VETERAN" (upper case like the other option buttons).
// The Menu style rows need the baked sheets (mclib/texture_assets.cpp menuStyleSheetBytes); a release without them offers no row.
static bool menuStyleArtPresent()
{
	static const bool present = []() {
		File f;
		return f.open("data/art/ui/menu_remastered/clean/mcl_mm_1.png") == NO_ERR;
	}();
	return present;
}

static std::string aiButtonText(long ai)
{
	std::string text = "AI: ";
	for (const char c : mc2::rules::aiLabel(ai)) text += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	return text;
}

constexpr int MSB_TAB0 = 200;
constexpr int MSB_TAB1 = 201;
constexpr int MSB_TAB2 = 202;
constexpr int MSB_TAB3 = 203;

constexpr int MSG_NEAR = 101;
constexpr int MSG_FAR = 102;
constexpr int MSG_TAB = 312;

constexpr int MSG_RESET = 309;

constexpr int MSG_GREEN = 400;
constexpr int MSG_REGULAR = 401;
constexpr int MSG_VETERAN = 402;
constexpr int MSG_ELITE = 403;

constexpr int MSG_BASE = 404;
constexpr int MSG_ACCENT = 405;

constexpr int MSG_UNLIMITED_AMMO = 406;
constexpr int MSG_LEFT_CLICK = 407;
constexpr int MSG_SAVE_TRANSCRIPT = 408;
constexpr int MSG_TUTORIALS = 409;

constexpr auto CTRL = 0x10000000;
constexpr auto SHIFT = 0x01000000;
constexpr auto ALT = 0x00100000;
constexpr auto WAYPT = 0x20000000;

HotKeyListItem*		HotKeyListItem::s_item = nullptr;


OptionsXScreen::OptionsXScreen()
{
	statics = nullptr;
	rects = nullptr;
	staticCount = rectCount = buttonCount = textCount = 0;
	buttons = nullptr;
	textObjects = nullptr;
	bDone = 0;
	curTab = 0;
	helpTextArrayID = 1;
}

OptionsXScreen::~OptionsXScreen()
{
	for (auto & tabArea : tabAreas)
		tabArea.reset();
}

int OptionsXScreen::indexOfButtonWithID(int id)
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

bool OptionsXScreen::init(FitIniFile* file)
{

	LogisticsScreen::init( *file, "Static", "Text", "Rect", "Button", "Edit" );

	// Route help captions into the defs help-text element (like the Mechlopedia).
	// Hovered defs buttons publish their helpDescLegacyId via ::helpTextID, which
	// the LogisticsScreen::update help block loads here. Covers the parent-page
	// controls (tab buttons, accept/cancel/default); per-tab control help arrives
	// with the ImGui widget conversion.
	defsHelpTextKey = "game.mcl_options.text.help_text";

	const char* fileNames[4] =
	{
		"mcl_optionsgraphics",
		"mcl_optionsaudio",
		"mcl_optionsgameplay",
		"mcl_optionshotkeys"
	};

	tabAreas[0] = std::make_unique_for_overwrite<OptionsGraphics>();
	auto* pGraphics = static_cast<OptionsGraphics*>(tabAreas[0].get());
	tabAreas[1] = std::make_unique_for_overwrite<OptionsAudio>();
	auto* pAudio = static_cast<OptionsAudio*>(tabAreas[1].get());
	tabAreas[2] = std::make_unique_for_overwrite<OptionsGamePlay>();
	auto* pPlay = static_cast<OptionsGamePlay*>(tabAreas[2].get());
	tabAreas[3] = std::make_unique_for_overwrite<OptionsHotKeys>();
	auto* pKeys = static_cast<OptionsHotKeys*>(tabAreas[3].get());

	FullPathFileName path;
	for ( int i = 0; i < 4;i++ )
	{
		path.init( artPath, fileNames[i], ".fit" );
		FitIniFile tmpFile;
		if ( NO_ERR != tmpFile.open( path ) )
		{
			char error[256];
			mc2::fmt::to_buf( error, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)) );
			Assert( 0, 0, error );
			return false;	
		}

		tabAreas[i]->init( tmpFile, "Static", "Text", "Rect", "Button", "Edit" );
		tabAreas[i]->moveTo( rects[2].x(), rects[2].y() );

	}

	// 640: offset x = -80, y = -90
	// 800: offset none
	// 1024: offset x = 113, y = 54
	// 1280: offset x = 240, y = 182
	// 1600: offset x = 400, y = 270

	long xOffset = 0;
	long yOffset = 0;

	switch (Environment.screenWidth)
	{
	case 640:
		xOffset = -80;
		yOffset = -90;
		break;

	case 1024:
		xOffset = 13;
		yOffset = 54;
		break;
	
	case 1280:
		xOffset = 240;
		yOffset = 182;
		break;
	
	case 1600:
		xOffset = 400;
		yOffset = 270;
		break;



	}

	move( xOffset, yOffset );


	pGraphics->init(xOffset, yOffset);
	pAudio->init(xOffset, yOffset);
	pPlay->init(xOffset, yOffset);
	pKeys->init(xOffset, yOffset);

	//Needs to be 8.3 or it won't go on the CD!!
	originalSettings.load( "OrgPrefs" );

	prefs.load();
	openedPrefs = std::make_unique<CPrefs>(prefs);


	for (const auto & tabArea : tabAreas)
		tabArea->begin();

	if ( mission && strlen( mission->getMissionFileName() ) )
	{
		getButton( MSB_TAB2 )->disable( true );
	}

	for (int i = 0; i < buttonCount; i++ )
	{
		if ( MSB_TAB0 > buttons[i].getID() || MSB_TAB3 < buttons[i].getID() )
			buttons[i].setMessageOnRelease( );
	}

	getButton( MSB_TAB0 )->press( true );
	if ( const int page = mc2::screen_settle::optionsPageOfScreen( mc2::gate::str<"MC2_BOOT_TO_SCREEN">() ) )   // front-end screenshot of another page
		handleMessage( aMSG_LEFTMOUSEDOWN, MSB_TAB0 + page );

	bShowWarning = 0;
	bSaveError = false;
	return true;
}

void OptionsXScreen::render()
{
	GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
	// Draw black backgrounds immediately (IsHUD=0) so camera.render() inside
	// tabAreas[0] can overdraw them in the GL framebuffer.  These must NOT go
	// through the HUD batch: flushHUDBatch runs after camera.render() and
	// would paint them on top of the 3D mech, hiding it.
	gos_SetRenderState( gos_State_IsHUD, 0 );
	drawRect( rect, 0xff000000 );
	rects[1].setColor( 0xff000000 );
	rects[1].render();
	gos_SetRenderState( gos_State_IsHUD, 1 );
	rects[1].setColor( 0 );
	// The Graphics ImGui window composites above legacy dialog art. When a
	// modal owns the screen, submit only the modal over the black background.
	if ( bShowWarning || bSaveError )
	{
		LogisticsOneButtonDialog::instance()->render();
		return;
	}
	if ( curTab == 3 && static_cast<OptionsHotKeys&>(*tabAreas[3]).isShowingDialog() )
	{
		LogisticsOKDialog::instance()->render();
		return;
	}

	if ( curTab < 2 )
		tabAreas[curTab]->render();
	if ( curTab > 0 ) mc2::screen_settle::g_optionsPage = mc2::screen_settle::kPageAudio + curTab - 1;
	LogisticsScreen::render();


	getButton( MSB_TAB0 + curTab )->render();

	if ( curTab >= 2 )
		tabAreas[curTab]->render();
}

int	OptionsXScreen::handleMessage( unsigned long message, unsigned long who)
{
	if ( aMSG_LEFTMOUSEDOWN == message )
	{
		switch ( who )
		{

		case MSB_TAB0:
		case MSB_TAB1:
		case MSB_TAB2:
		case MSB_TAB3:
		{
			for ( int i = MSB_TAB0; i < MSB_TAB3+1; i++ )
				getButton( i )->press( 0 );
			getButton( who )->press( true );
			if ( curTab == 0 && who != MSB_TAB0 ) static_cast<OptionsGraphics*>(tabAreas[0].get())->cancelCapture(); curTab = who - MSB_TAB0;
		}
			break;

		case YES:
			{
				const auto sizeBefore = prefs.sizeFields();
				int oldDepth = prefs.bitDepth;
				// end() writes the draft into prefs, the campaign rules and the live hotkeys: keep the opening state in case the save fails.
				const CPrefs prefsBefore = prefs;
				const bool keepRules = LogisticsData::instance && !MPlayer && !mc2::net::active();
				const mc2::rules::GameRules rulesBefore = keepRules ? LogisticsData::instance->rules() : mc2::rules::GameRules{};
				const std::vector<MissionInterfaceManager::Command> commandsBefore(MissionInterfaceManager::getCommands(), MissionInterfaceManager::getCommands() + MAX_COMMAND);
					const std::vector<bool> movedBefore(MissionInterfaceManager::getWasdMoved(), MissionInterfaceManager::getWasdMoved() + MAX_COMMAND);
				// end() empties the hotkey list: keep the edited rows for a retry.
				const auto draftKeys = static_cast<OptionsHotKeys&>(*tabAreas[3]).draftKeys();
				for (const auto & tabArea : tabAreas)
					tabArea->end();

				if (!prefs.save())
				{
					// Keep the page open so the player can retry: put back everything end() changed outside the widgets, so a retry (and CANCEL) start from the opening state.
					prefs = prefsBefore;
					if (keepRules) LogisticsData::instance->setRules(rulesBefore);
					std::copy(commandsBefore.begin(), commandsBefore.end(), MissionInterfaceManager::getCommands());
						std::copy(movedBefore.begin(), movedBefore.end(), MissionInterfaceManager::getWasdMoved());
					tabAreas[3]->begin();   // end() emptied the hotkey list: rebuild it from the live keys, now restored in commands[] ...
					static_cast<OptionsHotKeys&>(*tabAreas[3]).restoreDraftKeys( draftKeys );   // ... then lay the edited rows over it
					if (!(mission && strlen( mission->getMissionFileName() )))   // end() cleared the preview mech; the colour rects still hold the draft
					{
						auto & play = static_cast<OptionsGamePlay&>(*tabAreas[2]);
						play.restorePreview();
					}
					LogisticsOneButtonDialog::instance()->setText( IDS_DIALOG_OK, IDS_DIALOG_OK, IDS_DIALOG_OK );
					LogisticsOneButtonDialog::instance()->setText( "Could not save options.cfg. Render settings already applied were kept; your other changes, including screen size, were not saved." );
					LogisticsOneButtonDialog::instance()->begin();
					bSaveError = true;
					return 1;
				}
				prefs.applyPrefs(0);
				LoadScreenWrapper::changeRes();
				// A pick applies also when it equals the saved size: a window resized by hand goes back to it.
				if (static_cast<OptionsGraphics*>(tabAreas[0].get())->sizePicked || mc2::earlycfg::optionsApplyNeeded(sizeBefore, prefs.sizeFields()))
					gos_ApplyOptionsResolution(prefs.resolutionX, prefs.resolutionY);

				int newDepth = prefs.bitDepth;

				// A size change applies at once (the display mode or the window), so it needs no "next mission" notice.
				if ( newDepth != oldDepth )
				{
					LogisticsOneButtonDialog::instance()->setText( IDS_SWAP_RESOLUTION_WARNING, IDS_DIALOG_OK, IDS_DIALOG_OK );
					LogisticsOneButtonDialog::instance()->begin();
					bShowWarning = true;
				}
				else
					bDone = true;

				return 1;
			}
			break;
		case NO:
			{
				(dynamic_cast<OptionsGamePlay *>(tabAreas[2].get()))->resetCamera();
				static_cast<OptionsGraphics*>(tabAreas[0].get())->cancel();
				// Graphics rows save options.cfg as they change, and each save carries the live audio values too: put back the opening file.
				// If that write fails, the opening values still apply for this session.
				if (!openedPrefs || prefs.restore(*openedPrefs))
					prefs.load();
				prefs.applyPrefs(0);
				bDone = true;
				return 1;
			}
			break;

		}
	}

	return 0;

}

void OptionsXScreen::closeForQuestion()
{
	if ( bShowWarning )
		bDone = true;	// ACCEPT has saved already, only its restart notice was still up
	else
		handleMessage( aMSG_LEFTMOUSEDOWN, NO );
}

bool OptionsXScreen::isDone()
{
	return bDone;
}

void OptionsXScreen::update()
{

	if ( bShowWarning || bSaveError )
	{
		// ACCEPT opens the notice on mouse-down. Its release must never
		// dismiss the notice as an outside click.
		LogisticsOneButtonDialog::instance()->update(false);
		if ( LogisticsOneButtonDialog::instance()->isDone() )
		{
			LogisticsOneButtonDialog::instance()->end();
			if (bSaveError) bSaveError = false;
			else bDone = true;
		}

		return;
	}
	if ( (curTab == 0 && static_cast<OptionsGraphics&>(*tabAreas[0]).isShowingDialog()) ||
	     (curTab == 3 && static_cast<OptionsHotKeys&>(*tabAreas[3]).isShowingDialog()) )
	{
		tabAreas[curTab]->update();
		return;
	}

	// An Escape pressed while the DEFAULT question, a list or the CUSTOM COLOR panel is open closes that one only; the release must not cancel the screen.
	if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_PRESSED )
		escapeInTab = ( curTab == 0 && static_cast<OptionsGraphics*>(tabAreas[0].get())->ownsEscape() )
			|| ( curTab == 1 && static_cast<OptionsAudio*>(tabAreas[1].get())->ownsEscape() )
			|| ( curTab == 2 && static_cast<OptionsGamePlay*>(tabAreas[2].get())->ownsEscape() )
			|| mcui::typing();   // ... and one pressed while a number is typed ends only that entry
	if ( curTab != 3 && gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED && !escapeInTab )
	{
		handleMessage( aMSG_LEFTMOUSEDOWN, NO );
		return;
	}

	mc2::menufocus::setGroup( this, tabAreas[curTab].get(), tabAreas[curTab]->hasDefsUiPage() );   // ACCESS-10: parent and tab page share one focus ring
	mc2::menufocus::claimKeyboard();   // while Options updates, its focus ring is the only keyboard owner
	LogisticsScreen::update();
	// CANCEL restored prefs this frame: the tab must not copy its sliders back over them.
	if ( bShowWarning || bSaveError || bDone )
		return;

	// The parent update may have selected another tab: that page joins the group with no focus, so a focus it kept from before cannot act on this release.
	mc2::menufocus::setGroup( this, tabAreas[curTab].get(), tabAreas[curTab]->hasDefsUiPage() );
	tabAreas[curTab]->update();
	if ( curTab == 0 && !defsHelpHovered && tabAreas[0]->hasDefsUiPage() )
		setDefsElementText( defsHelpTextKey, static_cast<const OptionsGraphics*>(tabAreas[0].get())->helpText() );
}

void OptionsXScreen::updateOptions()
{
}


//////////////////////////////////////////////
/*
ResModes resModes[10] = {
	 640, 480, 16,
	 640, 480, 32, 
	 800, 600, 16, 
	 800, 600, 32, 
	1024, 768, 16, 
	1024, 768, 32, 
	1280,1024, 16, 
	1280,1024, 32, 
	1600,1200, 16, 
	1600,1200, 32
};

bool availableMode[10] = {
	true,true,true,true,true,
	true,true,true,true,true
};
*/


void OptionsGraphics::init(long xOffset, long yOffset)
{
	FullPathFileName path;
	path.init( artPath, "mcl_options_combobox0", ".fit" );
	FitIniFile file;
	if ( NO_ERR !=file.open( path ) )
	{
		char error[256];
		mc2::fmt::to_buf( error, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)) );
		Assert( 0, 0, error );
		return;	
	}

	getButton( MSG_RESET )->setMessageOnRelease();

	resolutionList.init( &file, "PlayerNameComboBox" );
	resolutionList.move( globalX(), globalY() );
	resolutionList.move( xOffset, yOffset );
	resolutionList.ListBox().setOrange( true );

    // Count and read the same (active) display: a second monitor can offer a different number of modes than display 0.
    const auto displayIndex = gos_GetWindowDisplayIndex();
    struct Displays {
        int count(int display) { return gos_GetNumDisplayModes(display); }
        bool read(int display, int index, int* w, int* h, int* bpp) { return gos_GetDisplayModeByIndex(display, index, w, h, bpp); }
    } displays;
    const std::vector<mc2::present::ListedMode> listed = mc2::present::listDisplayModes(displays, displayIndex);
    const int num_modes = static_cast<int>(listed.size());
    // end() keeps the list for an ACCEPT retry, so a reopened screen drops the old one here.
    resolutionModes.reset(); resolutionModesStr.reset(); numResolutionModes = 0;
    resolutionModes = std::make_unique_for_overwrite<ResModes[]>(num_modes + 2);
    resolutionModesStr = std::make_unique_for_overwrite<std::unique_ptr<char[]>[]>(num_modes + 2);

    // RES-LIST-DEDUPE-1: SDL enumerates one mode per refresh-rate/pixel-format,
    // so every WxH showed up ~4x in the combo. Keep the first occurrence of
    // each WxHxbpp (SDL lists highest refresh first); numResolutionModes ends
    // up as the UNIQUE count and stays in sync with the combo indices.
    // Hide sizes the display cannot show (a DCI 4096x2160 mode on a 3840x2160 desktop). Filtered when the screen opens.
    int deskW = 0, deskH = 0;
    if ( !gos_GetDesktopDisplaySize(displayIndex, &deskW, &deskH) ) deskW = deskH = 0;
    int unique = 0;
    int listedDepth = 0;
    for ( int i = 0; i < num_modes; ++i ) {
        ResModes m;
        m.xRes = listed[i].w; m.yRes = listed[i].h; m.bitDepth = listed[i].bpp > 16 ? 32 : (listed[i].bpp > 0 ? 16 : 0);
        if ( !mc2::displayfit::fits(m.xRes, m.yRes, deskW, deskH) ) continue;
        if ( listedDepth == 0 && m.bitDepth > 0 ) listedDepth = m.bitDepth;
        bool dup = false;
        for ( int j = 0; j < unique; j++ ) {
            if ( resolutionModes[j].xRes == m.xRes &&
                 resolutionModes[j].yRes == m.yRes ) { dup = true; break; }
        }
        if ( dup ) continue;
        resolutionModes[unique] = m;
        resolutionModesStr[unique] = std::make_unique_for_overwrite<char[]>(256);
        S_snprintf(resolutionModesStr[unique].get(), 256, "%dx%d", m.xRes, m.yRes);
        resolutionList.AddItem( resolutionModesStr[unique].get(), 0xffffffff );
        ++unique;
    }
    if ( deskW > 0 && deskH > 0 ) {
        bool have = false;
        for ( int j = 0; j < unique; ++j )
            if ( resolutionModes[j].xRes == deskW && resolutionModes[j].yRes == deskH ) { have = true; break; }
        if ( !have ) {
            resolutionModes[unique] = { deskW, deskH, listedDepth > 0 ? listedDepth : 32 };
            resolutionModesStr[unique] = std::make_unique_for_overwrite<char[]>(256);
            S_snprintf(resolutionModesStr[unique].get(), 256, "%dx%d", deskW, deskH);
            resolutionList.AddItem( resolutionModesStr[unique].get(), 0xffffffff );
            ++unique;
        }
    }
    numResolutionModes = unique;
    desktopW = deskW; desktopH = deskH;

	file.close();

	path.init( artPath, "mcl_options_combobox2", ".fit" );
	if ( NO_ERR !=file.open( path ) )
	{
		char error[256];
		mc2::fmt::to_buf( error, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)) );
		Assert( 0, 0, error );
		return;	
	}

	getButton( MSG_RESET )->setMessageOnRelease();

	cardList.init( &file, "PlayerNameComboBox" );
	cardList.move( globalX(), globalY() );
	cardList.move( xOffset, yOffset );
	cardList.ListBox().setOrange( true );

	DWORD numDevices = 0;
	numDevices = gos_GetMachineInformation( gos_Info_NumberDevices );

	//Theoretically impossible but config would probably like to know if it happens!
	if (numDevices <= 0)
		STOP(("GameOS said there were no video cards in the system!"));

	long usableCardCount = 0;
	for ( DWORD i = 0; i < numDevices; ++i )
	{
		DWORD minTextureRam = 6291456;

		//If we are a Voodoo 2, we may be a 4/8 or a 4/4.  Try allowing a 4/4 to run
		// and see what happens!!  NO good has come of this!
		/*
		if ((gos_GetMachineInformation(gos_Info_GetDeviceVendorID,i) == 0x121a) &&
			(gos_GetMachineInformation(gos_Info_GetDeviceDeviceID,i) == 0x0002))
			minTextureRam = 4096000;
		*/

		if (gos_GetMachineInformation(gos_Info_GetDeviceLocalMemory, i) >= minTextureRam)
		{
			const char *deviceName = reinterpret_cast<const char*>(gos_GetMachineInformation( gos_Info_GetDeviceName, i));
		
			//Save name to other string here.
			cardList.AddItem( deviceName, 0xffffffff );

			if ( Environment.FullScreenDevice == i )
				cardList.SelectItem( usableCardCount );

			usableCardCount++;
		}
	}

//ALL of this is a lie.  Code is now correct but I would ignore this.
// Sorry Heidi!
// -fs

//Turns out, its the same for both.

//Environment.Renderer tells you what device you are currently using as follows:
//	If the value is 0 or 1 you are using the default device or the primary display adapter (One and the same always)
//	If the value is 2 you are using the second video card.
//	If the value is 3 you are using BLADE software renderer.

//If you set the values to any of the above, you will switch to that device.


	for (int i = 0; i < buttonCount; i++ )
	{
		buttons[i].setPressFX( LOG_VIDEOBUTTONS );
		buttons[i].setHighlightFX( LOG_DIGITALHIGHLIGHT );
		buttons[i].setDisabledFX( LOG_WRONGBUTTON );
	}


	move( xOffset, yOffset );

	helpTextArrayID = 1;



	
}

extern void gos_SetPostFxOptions(int casEnabled, float casSharpness, int tonemapMode);   // GameOS/gameos/gos_postprocess.cpp
namespace mc2vk { void setFsrBelowNative(bool on); }   // GameOS/gameos/vk_upscalers.cpp
extern int gos_AcceptedDeviceCount();                 // GameOS/gameos/gameos_graphics_capi.cpp: the Video card picker
extern const char* gos_AcceptedDeviceName(int i);
extern const char* gos_AcceptedDeviceUuid(int i);
extern const char* gos_ActiveDeviceName();
extern std::vector<std::string> gosAudio_PlaybackDeviceNames();   // GameOS/gameos/gameos_sound.cpp
extern void gosAudio_SetBackgroundMute(bool on);
namespace {
// Publish, then push the post-FX options (sharpening, tone mapping) that the post-process holds outside RenderOptions, so they apply live too.
void publishGraphics( const mc2::options::RenderOptions& opts )
{
	const float previousFov = mc2::options::current().cameraFov;
	mc2::options::publish( opts );
	const auto& live = mc2::options::current();
	gos_SetPostFxOptions( live.postCas ? 1 : 0, live.postCasSharpness, live.tonemapMode );
	mc2vk::setFsrBelowNative( live.upscaler != 0 );
	autosave::applyOption( live.autosave );
	if ( eye && live.cameraFov != previousFov )	// Field of view applies at once to the camera in play
		eye->applyFovOption( live.cameraView, live.cameraFov );
}
}  // namespace

void OptionsGraphics::resetGraphics()
{
	// DEFAULT is the preset this device starts on (High for most). Resolution, display and frame pacing stay as the player set them.
	// On the ADVANCED and ACCESSIBILITY pages DEFAULT resets that page's rows only.
	auto opts = mc2::options::current();
	if ( advancedPage )
		mc2::options::gfxpanel::resetAdvanced( opts );
	else if ( accessPage )
		mc2::options::gfxpanel::resetAccessibility( opts, toggles );
	else if ( controlsPage )
	{
		mc2::options::gfxpanel::resetControls( opts );
		const mc2::options::gfxpanel::Toggles shipped;
		toggles.scrollSpeed = shipped.scrollSpeed;
		toggles.zoomSpeed = shipped.zoomSpeed;
		prefs.gamepadBindings[0] = '\0';   // the gamepad rows go back to the shipped buttons
		gos::gamepad::g_bindings = gos::gamepad::kDefaultBindings;
		padRebind = -1;
		gos::gamepad::g_capturing = false;
		joyRebind = -1;
		gos::joystick::g_capturing = false;
		prefs.joystickBindings[0] = '\0';
		gos::joystick::g_bindings = gos::joystick::Bindings{};
	}
	else
	{
		// The first-launch pick of this device (Steam Deck: Medium at 75%), as the menu promises; High where the device is unknown.
		namespace aq = mc2::options::autoquality;
		mc2::options::gfxpanel::resetQualityEffects( opts );
		aq::applyPick( aq::pickPreset( mc2::options::g_device ), opts, toggles );
	}
	if ( PlayerFrontEnd::saveRenderOptions && PlayerFrontEnd::saveRenderOptions( opts ) )
		publishGraphics( opts );
}

int		OptionsGraphics::handleMessage( unsigned long message, unsigned long fromWho )
{
	if ( fromWho == MSG_RESET )
	{
		resetPrompt = true;
		LogisticsOKDialog::instance()->setText( IDS_DIALOG_OK, IDS_DIALOG_NO, IDS_DIALOG_YES );
		LogisticsOKDialog::instance()->setText( "Reset these graphics settings to the defaults?" );
		LogisticsOKDialog::instance()->begin();
	}
	return 1;
}

void OptionsGraphics::render()
{
	LogisticsScreen::render();
	if (!hasDefsUiPage())
	{
		resolutionList.render();
		cardList.render();
	}
	else if (!resetPrompt)
		drawPanel();
	if (resetPrompt)
		LogisticsOKDialog::instance()->render();
}

// The v2 page keeps only the DEFAULT button and the help box; every other element of the old tab is replaced by drawPanel().
void OptionsGraphics::hideLegacyElements()
{
	if (legacyHidden)
		return;
	static const char* const kHidden[] = {
		"button.check_box_pilot_videos", "button.check_box_terrain_detail", "button.check_box_shadows",
		"button.check_box_high_object_detail", "button.check_box_local_shadows", "button.check_box_non_weapon_fx",
		"button.check_box_hardware_rasterizer", "button.check_box_use_async_mouse",
		"text.resolution_header", "text.video_card_header",
		"rect.pilot_videos", "rect.shadows", "rect.local_shadows", "rect.hardware_rasterizer", "rect.detail_textures",
		"rect.high_object_detail", "rect.nonweapon_effects", "rect.hardware_mouse_update", "rect.resolution", "rect.video_card",
		"metadata.resolution_drop_down", "metadata.video_card_selection_drop_down",
		"text.water_reflections", "text.water_detail", "combo.water_reflections", "combo.water_detail",
		"text.frame_limit", "text.vsync", "combo.frame_limit", "combo.vsync", "text.background", "combo.background",
		"text.water_status", "combo.resolution", "combo.video_card"};
	bool any = false;
	for (const char* suffix : kHidden)
		any |= setDefsElementVisible(std::string("game.mcl_optionsgraphics.") + suffix, false);
	legacyHidden = any;
}

// Options > GRAPHICS: presets on top, then Display / Quality / Effects / Performance as label-left, control-right rows (the layout idea of
// BATTLETECH 2018's options screen, in MC2's colours). The row table and presets are GuiRuntime/GraphicsPanelModel.h.
void OptionsGraphics::drawPanel()
{
	namespace gp = mc2::options::gfxpanel;
	namespace gl = mc2::options::gfxpanel::layout;
	if (!ImGui::GetCurrentContext())
		return;
	mc2::screen_settle::g_optionsPage = accessPage ? mc2::screen_settle::kPageAccessibility : advancedPage ? mc2::screen_settle::kPageAdvanced : controlsPage ? mc2::screen_settle::kPageControls : mc2::screen_settle::pageOfTab(graphicsTab);
	float rx, ry, rw, rh;
	if (!getDefsElementScreenRect("game.mcl_optionsgraphics.text.help_text", rx, ry, rw, rh) || rw <= 0.f || rh <= 0.f)
		return;
	// The help text sits at page-local (51,306,505,55); the tab area is page-local (0,0,610,297).
	const float kx = rw / 505.f, ky = rh / 55.f;
	float drawW = 0.f, drawH = 0.f;
	const float drawableH = GuiRuntime::GetDisplaySize(drawW, drawH) && drawH > 0.f ? drawH : static_cast<float>(Environment.screenHeight);
	// The 1280x800 page is the measure: at 1080 and up text, rows and gaps grow by the same 1.7 (a page units proportion, so any window size looks alike)
	// and a busy tab scrolls whole rows exactly as it does there.
	constexpr float kTallScale = 1.7f;
	gl::Metrics lm = gl::metricsFor(drawableH, ky);
	float uiS = gl::smallScreenScale(drawableH, ky);
	if (uiS <= 1.f)
	{
		uiS = kTallScale;
		lm.font *= uiS; lm.framePadY *= uiS; lm.spacingY *= uiS; lm.headerGap *= uiS;
		lm.labelFrac = std::min(0.5f, lm.labelFrac * uiS);
	}
	const bool smallScreen = uiS > 1.f;
	const bool subpage = advancedPage || controlsPage || accessPage;
	const float px = rx - 51.f * kx, py = ry - 306.f * ky, pw = 610.f * kx, ph = gl::panelHeight(subpage || smallScreen) * ky;   // ends above DEFAULT

	// A page that scrolls ends on a whole row: the window is the header plus a whole number of rows (measured last frame), and scrolling stops on row boundaries.
	static float rowsTop = 0.f, rowPitch = 0.f, rowGap = 0.f, lastScrollY = 0.f;
	static bool pageScrolls = false;
	float winH = ph;
	static float rowTops[64];   // where each row began last frame (window coordinates): the real layout, not a pitch guess
	static int rowCount = 0;
	static int lastPage = -1;
	const int page = static_cast<int>(mc2::screen_settle::g_optionsPage);
	const bool pageChanged = std::exchange(lastPage, page) != page;
	if (pageChanged) pageScrolls = false;   // the rows measured last frame are the other page's
	if (pageScrolls && rowPitch > 4.f && rowsTop > 0.f)
	{
		float end = 0.f;   // the window ends on the bottom edge of the last row that fits whole
		for (int i = 0; i < rowCount; ++i)
			if (i >= 3 && rowTops[i] - rowGap <= ph) end = std::max(end, rowTops[i] - rowGap);
		if (end > 0.f) winH = end + 2.f;   // with the bottom line of its frames
	}
	rowCount = 0;
	ImGui::SetNextWindowPos(ImVec2(px, py));
	ImGui::SetNextWindowSize(ImVec2(pw, winH));
	const ImVec4 amber(1.f, 0.54f, 0.f, 1.f), amberDim(1.f, 0.54f, 0.f, 0.75f), none(0.f, 0.f, 0.f, 0.f);
	ImGui::PushStyleColor(ImGuiCol_WindowBg, none);
	ImGui::PushStyleColor(ImGuiCol_Text, amber);
	ImGui::PushStyleColor(ImGuiCol_FrameBg, none);   // the MC2 art (mcui::) is the frame
	ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, none);
	ImGui::PushStyleColor(ImGuiCol_FrameBgActive, none);
	ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.41f, 0.44f, 0.48f, 1.f));   // the steel of the lists
	ImGui::PushStyleColor(ImGuiCol_CheckMark, none);
	ImGui::PushStyleColor(ImGuiCol_SliderGrab, none);
	ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, none);
	ImGui::PushStyleColor(ImGuiCol_Button, none);
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, none);
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, none);
	ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.f, 0.f, 0.f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.f, 0.18f, 0.33f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.f, 0.26f, 0.46f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_Separator, amberDim);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.f * kx, 2.f * ky));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, std::max(4.f * kx, 6.f * uiS));
	const float sc = 1.f;   // small screens scroll instead of squeezing readable rows
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.f * kx, lm.framePadY * ky * sc));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.f * kx, lm.spacingY * ky * sc));
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0.f);
	if (pageChanged) ImGui::SetNextWindowScroll(ImVec2(0.f, 0.f));
	const bool open = ImGui::Begin("##options_graphics", nullptr,
		ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
		ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_AlwaysVerticalScrollbar);   // the bar's width is always taken: the columns do not jump between pages
	hoveredHelp = nullptr;
	const bool opened = pageChanged || ImGui::IsWindowAppearing();   // every page opens at its top
	if (opened) lastScrollY = 0.f;
	if (open)
	{
		const gl::Rect hole = gl::inputHole(subpage || smallScreen);   // DEFAULT must receive its own clicks
		if (hole.w > 0.f)
		{
			// Whole pixels, rounded outward from the window's real position (ImGui truncates the hole to shorts).
			const ImVec2 wp = ImGui::GetWindowPos();
			const gl::PixRect hp = gl::holePixels(hole, px, py, kx, ky, wp.x, wp.y);
			ImGui::SetWindowHitTestHole(ImGui::GetCurrentWindow(), ImVec2(wp.x + static_cast<float>(hp.x), wp.y + static_cast<float>(hp.y)), ImVec2(static_cast<float>(hp.w), static_cast<float>(hp.h)));
		}
		// MC2's UI face (the page's "Agency" slot), sized from the panel scale; popups open at the default size, so they push it again.
		ImFont* const font = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", static_cast<int>(lm.font * ky)));
		ImGui::PushFont(font);
		// The list takes the width the caller set with SetNextItemWidth (the row's control width less a "restart" tag).
		const auto comboOpen = [&](const char* id, const char* preview) { return mcui::comboOpen(id, preview, 0.f, font); };
		const auto comboClose = []() { mcui::comboClose(); };
		auto opts = mc2::options::current();
		bool changed = false;
		const char* help = nullptr;

		// Presets row (main page) with the ACCESSIBILITY and ADVANCED buttons; each of those pages shows only its title and BACK.
		// Button widths come from the measured captions (the face is pushed), so a larger text size widens them instead of clipping.
		const auto buttonW = [&](const char* text, float units) { return std::max(units * kx, ImGui::CalcTextSize(text).x + 8.f * kx); };
		const float advW = std::max(buttonW("ADVANCED", gl::kPageBtnW), buttonW("CONTROLS", gl::kPageBtnW));
		const float accW = buttonW("ACCESSIBILITY", gl::kAccW);
		const float btnGap = gl::kPageBtnGap * kx;
		const float groupW = advW * 2.f + accW + 2.f * btnGap;
		const auto pageButton = [&](bool ownRow = false) {
			if (advancedPage || controlsPage || accessPage)
			{
				ImGui::SameLine(ImGui::GetContentRegionMax().x - advW);
				if (mcui::button("BACK", ImVec2(advW, 0.f)))
				{
					advancedPage = controlsPage = accessPage = false;
					cancelCapture();
				}
				if (ImGui::IsItemHovered())
					help = "Back to the main graphics options.";
				return;
			}
			const float left = std::max(0.f, ImGui::GetContentRegionMax().x - groupW);
			if (ownRow || ImGui::GetItemRectMax().x + btnGap > ImGui::GetWindowPos().x - ImGui::GetScrollX() + left)   // no room beside the row: the page buttons take their own, right-aligned
				ImGui::SetCursorPosX(left);
			else
				ImGui::SameLine(left);
			if (mcui::button("ACCESSIBILITY", ImVec2(accW, 0.f)))
				accessPage = true;
			if (ImGui::IsItemHovered())
				help = "Options for players sensitive to flashing light, or with low vision, hearing or motor needs. Each is off until you change it.";
			ImGui::SameLine(0.f, btnGap);
			if (mcui::button("CONTROLS", ImVec2(advW, 0.f)))
			{
				padRejectNote.clear();
				controlsPage = true;
			}
			if (ImGui::IsItemHovered())
				help = "Camera, pilot mode and game options.";
			ImGui::SameLine(0.f, btnGap);
			if (mcui::button("ADVANCED", ImVec2(advW, 0.f)))
				advancedPage = true;
			if (ImGui::IsItemHovered())
				help = "Per-texture filtering (anisotropic), texture sharpness, prop specular AA and tone mapping.";
		};
		if (advancedPage || controlsPage || accessPage)
		{
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(accessPage ? "ACCESSIBILITY" : advancedPage ? "ADVANCED" : "CONTROLS");
			pageButton();
		}
		else
		{
			namespace aq = mc2::options::autoquality;
			const aq::Shown shown = aq::shownPreset(opts, toggles, mc2::options::g_device);
			const gp::Preset active = shown.preset;
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted("PRESETS");
			const float presetStart = ImGui::GetItemRectMax().x - (ImGui::GetWindowPos().x - ImGui::GetScrollX()) + 4.f * kx;
			const float presetX0 = std::max(gl::kPresetX0 * kx, presetStart);
			const float bw = buttonW("Medium", gl::kPresetW);
			for (int i = 0; i < 5; ++i)
			{
				ImGui::SameLine(i == 0 ? presetX0 : 0.f, i == 0 ? -1.f : gl::kPresetGap * kx);
				const bool on = (static_cast<int>(active) == i);
				if (on && ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();   // opens on the active preset, not on the first button
				if (mcui::button(gp::kPresetNames[i], ImVec2(bw, 0.f), on) && i < 4)
				{
					gp::applyPreset(static_cast<gp::Preset>(i), opts, toggles);
					changed = true;
				}
				if (ImGui::IsItemHovered() && on && i == 3 && shown.textureAuto)
					help = "Ultra with texture quality on Auto, which picks the highest texture level that fits this card's video memory.";
				else if (ImGui::IsItemHovered())
					help = i < 4 ? "Sets every quality and effect option below at once. Resolution, frame rate and display choices are not changed."
					             : "Shown when your options do not match a preset exactly.";
			}
			// An automatic choice says so until the player saves a setting from this screen.
			const float presetEnd = ImGui::GetItemRectMax().x - (ImGui::GetWindowPos().x - ImGui::GetScrollX());
			const bool pageOwnRow = !gl::presetRowFitsPageButtons(presetEnd, ImGui::GetContentRegionMax().x, groupW, btnGap);
			const float noteRight = ImGui::GetItemRectMax().x + gl::kHdrNoteGap * kx + ImGui::CalcTextSize("chosen for your card").x;
			if (aq::g_chosen.active && active == aq::g_chosen.pick.preset &&
				noteRight <= ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x - (pageOwnRow ? 0.f : groupW))
			{
				ImGui::SameLine(0.f, gl::kHdrNoteGap * kx);
				ImGui::AlignTextToFramePadding();
				ImGui::TextColored(amberDim, "chosen for your card");
				if (ImGui::IsItemHovered())
					help = shown.textureAuto ? "Ultra (textures: Auto), chosen for your graphics card. Pick any preset or change a row to make your own choice."
					                         : "Chosen for your graphics card. Pick any preset or change a row to make your own choice.";
			}
			pageButton(pageOwnRow);
		}

		const bool tabbed = !(advancedPage || controlsPage || accessPage);
		// At least 6 px between the presets row, the tab strip and the first option (ImGui's item spacing already counts).
		const auto groupGap = [&]() { ImGui::Dummy(ImVec2(0.f, std::max(0.f, 6.f - ImGui::GetStyle().ItemSpacing.y))); };
		if (tabbed) groupGap();
		// Tab strip: mouse, Left / Right keys while no control is being edited, or the pad's LB / RB. The chosen tab is not saved.
		const uint32_t padNow = gos::gamepad::state().buttons, padNew = padNow & ~padTabButtons;   // edge: pressed this frame
		padTabButtons = padNow;
		if (tabbed)
		{
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
			{
				if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || (padNew & gos::gamepad::BTN_LB)) graphicsTab = (graphicsTab + gl::kTabCount - 1) % gl::kTabCount;
				if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || (padNew & gos::gamepad::BTN_RB)) graphicsTab = (graphicsTab + 1) % gl::kTabCount;
			}
			// The strip spans the control column; four tabs in a line while the longest caption fits, else two and two.
			const float stripW = smallScreen ? ImGui::GetContentRegionAvail().x : gl::kTabColW * kx;
			const float minTab = ImGui::CalcTextSize("PERFORMANCE").x + 2.f * ImGui::GetStyle().FramePadding.x;
			const int perLine = 4.f * minTab + 3.f * btnGap <= stripW ? 4 : 2;
			const float tabW = std::floor((stripW + btnGap) / perLine - btnGap);
			for (int i = 0; i < gl::kTabCount; ++i)
			{
				if (i % perLine) ImGui::SameLine(0.f, btnGap);
				const bool on = graphicsTab == i;
				if (mcui::button(gl::kGroupNames[static_cast<int>(gl::kTabGroups[i])], ImVec2(tabW, 0.f), on, true)) graphicsTab = i;   // the active tab's word is white on every page
				if (ImGui::IsItemHovered()) help = "Left / Right arrow keys or the pad's LB / RB also switch tabs.";
			}
		}
		groupGap();
		const float colGap = 8.f * kx;
		// Column plan (GuiRuntime/GraphicsPanelLayout.h): the main page is the active tab's single column; ADVANCED column 0 Texture filtering, column 1 Shading.
		const gl::Plan lp = gl::plan(advancedPage, controlsPage, accessPage, graphicsTab);
		const bool fullWidth = !lp.tabs || smallScreen;
		const float available = ImGui::GetContentRegionAvail().x;
		float colW = fullWidth ? (available - static_cast<float>(lp.columns - 1) * colGap) / static_cast<float>(lp.columns) : gl::kTabColW * kx;
		// Two columns that cannot hold the widest label beside a usable control stack into one.
		const float widest = controlsPage ? ImGui::CalcTextSize("JOYSTICK / HOTAS (EXPERIMENTAL)").x :
			accessPage ? ImGui::CalcTextSize("Speak focused item (prototype)").x : 0.f;
		const bool stack = lp.columns > 1 && widest > 0.f && colW < widest + 6.f * kx + gl::kMinControlW * kx;
		if (stack) colW = available;
		const float rowTop0 = ImGui::GetCursorPosY();
		rowsTop = rowTop0;
		rowGap = ImGui::GetStyle().ItemSpacing.y;
		rowPitch = ImGui::GetFrameHeight() + rowGap;
		for (int col = 0; col < lp.columns; ++col)
		{
			float labelW = colW * lm.labelFrac;
			{
				// Controls get at least half the column on a small screen; a label longer than its share pushes them right on any screen.
				float need = 0.f;
				const auto note = [&](const char* s) { need = std::max(need, ImGui::CalcTextSize(s).x); };
				for (int gi = 0; gi < lp.cols[col].count; ++gi)
				{
					const gl::Group gg = lp.cols[col].groups[gi];
					if (gg == gl::Group::Display) { note("Resolution"); note("Video card"); note("Monitor"); note("Display mode"); note("Classic look"); }
					if (gg == gl::Group::Gamepad) { for (int a = 0; a < gos::gamepad::kActionCount; ++a) note(gos::gamepad::kActionNames[a]); note("Gamepad"); note("JOYSTICK / HOTAS (EXPERIMENTAL)"); }
					for (const gp::Row& row : gp::kRows) if (gl::rowGroup(row) == gg) note(row.label);
				}
				if (smallScreen)
					labelW = std::min(colW - gl::kMinControlW * kx, std::max(colW * 0.5f, need + 6.f * kx));
				else if (need + 6.f * kx > labelW)
					labelW = std::min(colW - gl::kMinControlW * kx, need + 6.f * kx);
			}
			if (!stack)
				ImGui::SetCursorPos(ImVec2(std::floor(ImGui::GetStyle().WindowPadding.x + col * (colW + colGap)), rowTop0));
			ImGui::BeginGroup();
			for (int gi = 0; gi < lp.cols[col].count; ++gi)
			{
				const gl::Group grp = lp.cols[col].groups[gi];
				if (gl::rowsIn(grp) == 0)
					continue;   // an empty section draws as nothing
				if (!lp.tabs)   // a tab is its group's title
				{
					ImGui::TextUnformatted(gl::kGroupNames[static_cast<int>(grp)]);
					const ImVec2 a = ImGui::GetItemRectMin();
					const float y = ImGui::GetItemRectMax().y + 0.5f * ky;
					ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, y), ImVec2(a.x + colW, y), ImGui::GetColorU32(amberDim), 1.f);
					ImGui::Dummy(ImVec2(0.f, lm.headerGap * ky));
				}
				const auto beginRow = [&](const char* label, const char* rowHelp) {
					ImGui::PushID(label);
					const ImVec2 a = ImGui::GetCursorScreenPos();
					if (rowCount < 64 && (rowCount == 0 || ImGui::GetCursorPosY() > rowTops[rowCount - 1] + 1.f)) rowTops[rowCount++] = ImGui::GetCursorPosY();
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted(label);
					ImGui::SameLine(0.f, 0.f);
					ImGui::SetCursorScreenPos(ImVec2(a.x + labelW, a.y));
					ImGui::SetNextItemWidth(colW - labelW);
					if (ImGui::IsMouseHoveringRect(a, ImVec2(a.x + colW, a.y + ImGui::GetFrameHeight())) && ImGui::IsWindowHovered())
						help = rowHelp;
				};
				const auto endRow = [&]() { ImGui::PopID(); };

				if (grp == gl::Group::Display)
				{
					beginRow("Resolution", "Screen resolution. Applies when you press ACCEPT, windowed or fullscreen; a size the display refuses is not kept.");
					if (numResolutionModes > 0)
					{
						const int sel = resolutionList.GetSelectedItem();
						const bool unset = sel < 0 || sel >= numResolutionModes;   // no entry is the size in effect: none is shown as current
						if (comboOpen("##v", unset ? "" : resolutionModesStr[sel].get()))
						{
							for (int i = 0; i < numResolutionModes; ++i)
								if (ImGui::Selectable(resolutionModesStr[i].get(), !unset && i == sel)) resolutionList.SelectItem(i);
							comboClose();
						}
					}
					endRow();
					beginRow("Video card", "The graphics card the game runs on. A new choice is saved now and used the next time the game starts; Auto picks the card with the most video memory.");
					const int pickCards = gos_AcceptedDeviceCount();
					if (pickCards > 1)
					{
						// Automatic = the saved UUID is empty or names no card here: show the card in use.
						int sel = 0;
						bool found = false;
						for (int i = 0; i < pickCards && !found; ++i)
							if (prefs.gpuUuid[0] && std::strcmp(prefs.gpuUuid, gos_AcceptedDeviceUuid(i)) == 0) { sel = i; found = true; }
						for (int i = 0; i < pickCards && !found; ++i)
							if (std::strcmp(gos_ActiveDeviceName(), gos_AcceptedDeviceName(i)) == 0) { sel = i; found = true; }
						const bool differs = openGpuUuid != prefs.gpuUuid;
						const float tagW = differs ? ImGui::CalcTextSize("restart").x + 6.f * kx : 0.f;
						ImGui::SetNextItemWidth(colW - labelW - tagW);
						if (comboOpen("##v", gos_AcceptedDeviceName(sel)))
						{
							for (int i = 0; i < pickCards; ++i)
								if (ImGui::Selectable(gos_AcceptedDeviceName(i), i == sel))
								{
									std::snprintf(prefs.gpuUuid, sizeof(prefs.gpuUuid), "%s", gos_AcceptedDeviceUuid(i));
									if (PlayerFrontEnd::saveRenderOptions) PlayerFrontEnd::saveRenderOptions(opts);   // one save writes the key
								}
							comboClose();
						}
						if (differs) { ImGui::SameLine(0.f, 4.f * kx); ImGui::AlignTextToFramePadding(); ImGui::TextColored(amberDim, "restart"); }
					}
					else
					{
						const int cards = cardList.ListBox().GetItemCount();
						// Vulkan exposes the active adapter only. A read-only field
						// avoids drawing that same name in a redundant pop-up.
						if (cards == 1)
						{
							const auto* card = static_cast<const aTextListItem*>(cardList.ListBox().GetItem(0));
							ImGui::AlignTextToFramePadding();
							ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + colW - labelW);
							ImGui::TextUnformatted(card->getText());
							ImGui::PopTextWrapPos();
						}
						else if (cards > 1)
						{
							const auto cardName = [&](int i) {
								aTextListItem* t = dynamic_cast<aTextListItem*>(cardList.ListBox().GetItem(i));
								return t ? std::string(t->getText()) : std::string();
							};
							int sel = cardList.GetSelectedItem();
							if (sel < 0 || sel >= cards) sel = 0;
							if (comboOpen("##v", cardName(sel).c_str()))
							{
															for (int i = 0; i < cards; ++i)
									if (ImGui::Selectable(cardName(i).c_str(), i == sel)) cardList.SelectItem(i);
								comboClose();
							}
						}
					}
					endRow();
					{
						const auto& names = mc2::displaypick::g_displayNames;
						if (!names.empty())
						{
							beginRow("Monitor", "The display the window opens on. A new choice is saved now and used the next time the game starts; Primary uses the system's main display.");
							int sel = 0;
							for (size_t i = 0; i < names.size(); ++i)
								if (names[i] == prefs.monitor) sel = static_cast<int>(i) + 1;
							const bool differs = openMonitor != prefs.monitor;
							const float tagW = differs ? ImGui::CalcTextSize("restart").x + 6.f * kx : 0.f;
							ImGui::SetNextItemWidth(colW - labelW - tagW);
							if (comboOpen("##v", sel == 0 ? "Primary display" : names[static_cast<size_t>(sel - 1)].c_str()))
							{
								for (size_t i = 0; i <= names.size(); ++i)
									if (ImGui::Selectable(i == 0 ? "Primary display" : names[i - 1].c_str(), static_cast<int>(i) == sel))
									{
										std::snprintf(prefs.monitor, sizeof(prefs.monitor), "%s", i == 0 ? "" : names[i - 1].c_str());
										if (PlayerFrontEnd::saveRenderOptions) PlayerFrontEnd::saveRenderOptions(opts);
									}
								comboClose();
							}
							if (differs) { ImGui::SameLine(0.f, 4.f * kx); ImGui::AlignTextToFramePadding(); ImGui::TextColored(amberDim, "restart"); }
							endRow();
						}
					}
					beginRow("Display mode", "Windowed or full screen. Saved when you press ACCEPT; the screen changes when the next mission launches.");
					{
						int mode = fullScreenSel ? 1 : 0;
						static const char* const kModes[] = {"Windowed", "Fullscreen"};
						if (comboOpen("##v", kModes[mode]))
						{
							for (int m = 0; m < 2; ++m)
								if (ImGui::Selectable(kModes[m], m == mode)) fullScreenSel = m != 0;
							comboClose();
						}
					}
					endRow();
				}
				for (int i = 0; i < gp::kRowCount; ++i)
				{
					const gp::Row& row = gp::kRows[i];
					if (gl::rowGroup(row) != grp)
						continue;
					if ((row.rb == &mc2::options::RenderOptions::updatedTrees || row.rb == &mc2::options::RenderOptions::restoredLeaves) && !ModelOverrideRegistry::instance().hasTreeModels())
						continue;   // no tree models installed: the option would change nothing
					if (std::string_view(row.key) == "RestoredLeaves" && !ModelOverrideRegistry::instance().resolve("snag", "pine"))
						continue;   // the new trees are not installed
					if (gp::rowUnavailable(row.key, menuStyleArtPresent(), openOpts.autosave))
						continue;   // cannot work in this install: not offered, the saved value stays
					beginRow(row.label, row.help);
					// A changed row says when it takes effect (only while it differs from the value the screen opened with).
					const char* const appliesText = gp::appliesTag(gp::rowApplies(row, gp::rowValue(row, openOpts, openToggles), gp::rowValue(row, opts, toggles)));
					const bool showApplies = appliesText && gp::rowDiffers(row, opts, toggles, openOpts, openToggles);
					const float appliesW = showApplies ? ImGui::CalcTextSize(appliesText).x + 6.f * kx : 0.f;
					if (showApplies)
						ImGui::SetNextItemWidth(colW - labelW - appliesW);
					const auto sliderFloat = [&]( float& value, float lo, float hi, auto&& text ) {
						// A plain number needs less room than "1800 nits": the slider stays long enough for the value to stand right of it.
						char sizing[32];
						text( std::isfinite( value ) ? value : lo, sizing, sizeof sizing );
						const float valueW = ImGui::CalcTextSize( std::strlen( sizing ) > 6 ? "00000 nits" : "000.00" ).x + 4.f * kx + 14.f;
						// The slider keeps a usable travel: only when even that is gone the value drops to its own line.
						const float room = colW - labelW - ( showApplies ? appliesW : 0.f );
						const bool stacked = room - valueW < 40.f * kx;
						ImGui::SetNextItemWidth( std::max( 1.f, stacked ? room : room - valueW ) );
						// A typed value (Ctrl-click) is held to the slider range; a non-finite one falls to the low end.
						bool moved = mcui::slider( "##v", &value, lo, hi );
						if ( !std::isfinite( value ) ) value = lo;
						char shown[32];
						text( value, shown, sizeof shown );
						if ( !stacked ) ImGui::SameLine( 0.f, 4.f * kx );
						char least[32];
						text( lo, least, sizeof least );
						char most[32];
						text( hi, most, sizeof most );
						moved |= mcui::number( "##n", &value, lo, hi, shown, valueW - 4.f * kx, std::strcmp( least, "Auto" ) == 0, most );
						return moved;
					};
					if (row.ctl == gp::Ctl::Check)
					{
						bool v = gp::rowValue(row, opts, toggles) != 0;
						const bool unsupported = gp::rowNeedsRayTracing(row) && !mc2::options::rtSupported();
						if (unsupported) ImGui::BeginDisabled();
						if (mcui::checkbox("##v", &v, unsupported)) { gp::setRowValue(row, opts, toggles, v ? 1 : 0); changed = true; }
						if (unsupported)
						{
							ImGui::EndDisabled();
							ImGui::SameLine();
							ImGui::PushTextWrapPos(0.f);
							ImGui::TextColored(amberDim, "%s", gl::unsupportedNote());
							ImGui::PopTextWrapPos();
							if (ImGui::IsItemHovered() || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) help = "Not supported by this graphics card.";
						}
					}
					else if (row.ctl == gp::Ctl::Choice)
					{
						int idx = std::clamp(gp::rowValue(row, opts, toggles) - row.first, 0, row.count - 1);
						// UI scale: Large and Largest depend on the screen, so each entry carries the percent it gives here.
						const bool uiScaleRow = std::string_view(row.key) == "UiScale";
						const auto choiceText = [&](int c) {
							static char buf[4][40];
							if (!uiScaleRow || c < 2) return row.choices[c];
							mc2::fmt::to_buf(buf[c], "{} - {}% here", mc2::fmt::safe(row.choices[c]), gos_GetUiScaleStepPercent(c));
							return static_cast<const char*>(buf[c]);
						};
						if (comboOpen("##v", choiceText(idx)))
						{
							for (int c = 0; c < row.count; ++c)
								if (gp::choiceAvailable(row, row.first + c) && ImGui::Selectable(choiceText(c), c == idx)) { gp::setRowValue(row, opts, toggles, row.first + c); changed = true; }
							comboClose();
						}
					}
					else if (row.tf)
					{
						changed |= sliderFloat( toggles.*row.tf, row.lo, row.hi, []( float value, char* out, std::size_t size ) { std::snprintf( out, size, "%.2f", static_cast<double>( value ) ); } );
					}
					else
					{
						float& v = opts.*row.rf;
						if (std::string_view(row.key) == "CameraFov")
						{
							// The left stop (29) is Auto: the camera keeps the Camera view preset's own lens (stored as 0). 30..90 are whole degrees.
							float shown = v < 30.f ? 29.f : v;
							if (sliderFloat( shown, 29.f, row.hi, []( float value, char* out, std::size_t size ) {
								if ( value < 30.f ) std::snprintf( out, size, "Auto" );
								else std::snprintf( out, size, "%.0f deg", static_cast<double>( value ) );
							} ))
							{
								v = shown < 30.f ? 0.f : std::round(shown);
								changed = true;
							}
						}
						else if (std::string_view(row.key) == "HdrPeakNits")
							changed |= sliderFloat( v, row.lo, row.hi, []( float value, char* out, std::size_t size ) {   // 0 = ask the display
								if ( value < 1.f ) std::snprintf( out, size, "Auto" );
								else std::snprintf( out, size, "%.0f nits", static_cast<double>( value ) );
							} );
						else
						{
							// The scale and upscaler from before a typed entry: Escape brings both back.
							static float scaleBefore = 0.f;
							static int upscalerBefore = 0;
							const bool scaleRow = std::string_view(row.key) == "RenderScale";
							if ( scaleRow && !mcui::typing() ) { scaleBefore = v; upscalerBefore = opts.upscaler; }
							const bool moved = sliderFloat( v, row.lo, row.hi, [hi = row.hi]( float value, char* out, std::size_t size ) {
								std::snprintf( out, size, hi > 10.f ? "%.0f" : "%.2f", static_cast<double>( value ) );
							} );
							changed |= moved;
							if ( moved && scaleRow )
							{
								if ( v == scaleBefore ) opts.upscaler = upscalerBefore;
								gp::reconcileUpscaler( opts );   // a new scale replaces the FSR ratio: back to Spatial
							}
						}
					}
					if (showApplies)
					{
						ImGui::SameLine(0.f, 4.f * kx);
						ImGui::AlignTextToFramePadding();
						ImGui::TextColored(amberDim, "%s", appliesText);
					}
					endRow();
				}
				if (grp == gl::Group::Gamepad)
				{
					namespace gpad = gos::gamepad;
					// A waiting rebind takes the first button pressed after every button was released; clicking the row again cancels it.
					if (padRebind >= 0 && gpad::g_heldSource >= 0 && padWaitReleased)
					{
						if (padRebind == gpad::kTakeMech && !gpad::takeMechTacticalEligible(gpad::g_bindings, gpad::g_heldSource))
						{
							// The tactical view cannot activate this one: keep the working assignment.
							padRejectNote = "Take / release mech cannot use a trigger or a button the tactical view already uses. Choose another button.";
							padRebind = -1;
						}
						else if (gpad::rebindConflict(gpad::g_bindings, padRebind, gpad::g_heldSource))
						{
							padRejectNote = "That button is already in use by another action of the same kind. Choose another button.";
							padRebind = -1;
						}
						else if (gpad::tacticalConflict(gpad::g_bindings, padRebind, gpad::g_heldSource))
						{
							padRejectNote = "That button is already in use in tactical view. Choose another button.";
							padRebind = -1;
						}
						else
						{
							padRejectNote.clear();
							gpad::g_bindings.src[static_cast<size_t>(padRebind)] = gpad::g_heldSource;
							std::snprintf(prefs.gamepadBindings, sizeof(prefs.gamepadBindings), "%s", gpad::formatBindings(gpad::g_bindings).c_str());
							padRebind = -1;
							changed = true;   // one save writes the key
						}
					}
					padWaitReleased = gpad::g_heldSource < 0;
					// The button just bound stays out of the game until it is released: held, it would act as its new action (Menu on X = Escape, CANCEL).
					gpad::g_capturing = padRebind >= 0 || (gpad::g_capturing && gpad::g_heldSource >= 0);
					for (int a = 0; a < gpad::kActionCount; ++a)
					{
						beginRow(gpad::kActionNames[a], "Click, then press the pad button for this action. Click again to cancel. Sticks are fixed: left stick moves, right stick aims or moves the cursor.");
						const bool waiting = padRebind == a;
						const char* const shownButton = waiting ? "press a button..." : gpad::sourceLabel(gpad::g_bindings.src[static_cast<size_t>(a)]);
						if (mcui::button(shownButton, ImVec2(colW - labelW, 0.f), waiting))
						{
							padRebind = waiting ? -1 : a;
							padWaitReleased = false;
						}
						endRow();
						if (a == gpad::kTakeMech && !padRejectNote.empty())
							ImGui::TextColored(amberDim, "%s", padRejectNote.c_str());
					}
					beginRow("Gamepad", "Puts every pad button back to its shipped action.");
					if (mcui::button("RESET PAD", ImVec2(colW - labelW, 0.f)))
					{
						gpad::g_bindings = gpad::kDefaultBindings;
						prefs.gamepadBindings[0] = '\0';
						padRebind = -1;
						padRejectNote.clear();
						changed = true;
					}
					endRow();
					namespace gjoy = gos::joystick;
					beginRow("JOYSTICK / HOTAS (EXPERIMENTAL)", "A flight stick, throttle lever and pedals in pilot mode. Untested with real devices: please report the device name and what went wrong. Off opens no joystick. Use leg steering Keys to turn the legs with the stick.");
					if (mcui::button(prefs.joystickOn == 1 ? "ON" : "OFF", ImVec2(colW - labelW, 0.f), prefs.joystickOn == 1))
					{
						prefs.joystickOn = prefs.joystickOn == 1 ? 0 : 1;
						gjoy::setEnabled(prefs.joystickOn == 1);   // the capture below needs the devices open now; NO puts it back through applyPrefs
						joyRebind = -1;
						changed = true;
					}
					endRow();
					if (prefs.joystickOn == 1)
					{
						// A waiting row takes the first axis moved by more than half its travel, or the first button pressed; clicking the row again cancels it.
						std::string& got = joyRebind >= gjoy::kAxisCount ? gjoy::g_capturedButton : gjoy::g_capturedAxis;
						if (joyRebind >= 0 && !got.empty())
						{
							const size_t c = got.rfind(':');
							gjoy::Bind nb{got.substr(0, c), std::atoi(got.c_str() + c + 1), false};
							if (joyRebind < gjoy::kAxisCount) { nb.reversed = gjoy::g_bindings.axis[static_cast<size_t>(joyRebind)].reversed; gjoy::g_bindings.axis[static_cast<size_t>(joyRebind)] = nb; }
							else gjoy::g_bindings.button[static_cast<size_t>(joyRebind - gjoy::kAxisCount)] = nb;
							std::snprintf(prefs.joystickBindings, sizeof(prefs.joystickBindings), "%s", gjoy::formatBindings(gjoy::g_bindings).c_str());
							joyRebind = -1;
							changed = true;
						}
						gjoy::g_capturing = joyRebind >= 0;
						for (int r = 0; r < gjoy::kAxisCount + gjoy::kButtonCount; ++r)
						{
							const bool isAxis = r < gjoy::kAxisCount;
							const gjoy::Bind& bind = isAxis ? gjoy::g_bindings.axis[static_cast<size_t>(r)] : gjoy::g_bindings.button[static_cast<size_t>(r - gjoy::kAxisCount)];
							beginRow(isAxis ? gjoy::kAxisNames[r] : gjoy::kButtonNames[r - gjoy::kAxisCount], "Click, then move the axis or press the button. Click again to cancel.");
							const bool waiting = joyRebind == r;
							char label[48];
							if (bind.index < 0) std::snprintf(label, sizeof label, "Unbound");
							else std::snprintf(label, sizeof label, "%s %d%s", isAxis ? "axis" : "button", bind.index, bind.reversed ? " (reversed)" : "");
							// The Reverse box sits beside the button when the caption still fits, else under it.
							const char* const caption = waiting ? (isAxis ? "move the axis..." : "press a button...") : label;
							const float reverseW = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("Reverse").x + btnGap;
							const bool beside = isAxis && colW - labelW - reverseW >= ImGui::CalcTextSize(caption).x + 6.f * kx;
							if (mcui::button(caption, ImVec2(colW - labelW - (beside ? reverseW : 0.f), 0.f), waiting))
							{
								joyRebind = waiting ? -1 : r;
								if (joyRebind >= 0) gjoy::beginCapture();
							}
							if (isAxis)
							{
								if (beside) ImGui::SameLine();
								else ImGui::SetCursorPosX(ImGui::GetCursorPosX() + labelW);
								bool rev = bind.reversed;
								if (mcui::checkbox(("Reverse##joy" + std::to_string(r)).c_str(), &rev))
								{
									gjoy::g_bindings.axis[static_cast<size_t>(r)].reversed = rev;
									std::snprintf(prefs.joystickBindings, sizeof(prefs.joystickBindings), "%s", gjoy::formatBindings(gjoy::g_bindings).c_str());
									changed = true;
								}
							}
							endRow();
						}
					}
				}
				if (grp == gl::Group::Display)
				{
					beginRow("Classic look", "Sets every look option to the original game's: Classic trees and buildings, stock concrete, no tone mapping, sky, weather or fog darkening, original beams, missiles and decals. Speed options are not changed.");
					if (mcui::button("APPLY", ImVec2(colW - labelW, 0.f)))
					{
						gp::applyClassicLook(opts);
						changed = true;
					}
					endRow();
				}
			}
			ImGui::EndGroup();
		}

		if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
		{
			const float step = gl::framePitch(lm) * ky;
			float dy = 0.f;
			if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || (padNew & gos::gamepad::BTN_DDOWN)) dy += step;
			if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) || (padNew & gos::gamepad::BTN_DUP)) dy -= step;
			if (dy != 0.f) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + dy, 0.f, ImGui::GetScrollMaxY()));
		}
		pageScrolls = ImGui::GetScrollMaxY() > 1.f;
		if (pageScrolls && rowPitch > 4.f && !opened && ImGui::GetScrollY() > 1.f && !ImGui::IsMouseDown(0))   // the top is always a stop: snapping from it hid the page's heading
		{
			const float y = ImGui::GetScrollY(), maxY = ImGui::GetScrollMaxY();
			// The window's bottom edge lands on the bottom of a row: the stops are where a real row boundary meets that edge (rows differ in height, a pitch multiple drifts).
			const bool down = y >= lastScrollY;
			float snapped = down ? maxY : 0.f;
			for (int i = 0; i < rowCount; ++i)
			{
				const float stop = rowTops[i] - rowGap - winH;
				if (stop < 0.f || stop > maxY) continue;
				if (down ? stop >= y - .5f && stop < snapped : stop <= y + .5f && stop > snapped) snapped = stop;
			}
			if (std::fabs(snapped - y) > 1.f && y < maxY - 1.f) ImGui::SetScrollY(std::clamp(snapped, 0.f, maxY));
		}
		lastScrollY = ImGui::GetScrollY();
		if (changed)
		{
			if (PlayerFrontEnd::saveRenderOptions && PlayerFrontEnd::saveRenderOptions(opts))
				publishGraphics(opts);
			else
				help = "Could not save graphics settings.";
		}
		hoveredHelp = help;
		ImGui::PopFont();
	}
	listOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);   // Resolution, Video card or another list is open
	ImGui::End();
	ImGui::PopStyleVar(8);
	ImGui::PopStyleColor(16);
}

void OptionsGraphics::update()
{
	if (resetPrompt)
	{
		LogisticsOKDialog::instance()->update();
		if (LogisticsOKDialog::instance()->isDone())
		{
			resetPrompt = false;
			if (LogisticsOKDialog::instance()->getStatus() == YES)
				resetGraphics();
		}
		return;
	}
	if (hasDefsUiPage()) {
		hideLegacyElements();
		setDefsElementVisible("game.mcl_optionsgraphics.text.help_text", false);
		LogisticsScreen::update();
		return;
	}

	if ( resolutionList.IsExpanded() )
	{
		textObjects[helpTextArrayID].setText( "" );
		helpTextID = 0;
		resolutionList.update();
		if ( helpTextID )
			textObjects[helpTextArrayID].setText( helpTextID );
		bExpanded = true;
	}
	else
	{
		if ( !bExpanded )
		{
			LogisticsScreen::update();
		}

		if ( userInput->leftMouseReleased() )
			bExpanded = 0;

	}

//	if ( cardList.ListBox().GetItemCount() > 1 )
		cardList.update();

	if ( !mission || !strlen( mission->getMissionFileName() ) )
	{
		if ( !bExpanded )
			resolutionList.update(); // don't want to call 2x's
	}

	else if ( userInput->isLeftClick() &&
		resolutionList.pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
	{
		soundSystem->playDigitalSample( LOG_WRONGBUTTON );
	}

}

void OptionsGraphics::begin()
{
	helpTextArrayID = 1;
	reset(prefs);
	legacyHidden = false;
	resetPrompt = false;
	advancedPage = mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "options_advanced";   // front-end screenshot of the ADVANCED page
	controlsPage = mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "options_controls";   // ... and of the CONTROLS page
	accessPage = mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "options_accessibility";   // ... and of the ACCESSIBILITY page
	graphicsTab = mc2::screen_settle::tabOfScreen(mc2::gate::str<"MC2_BOOT_TO_SCREEN">());   // options_tab1..3: capture a given tab
	openGpuUuid = prefs.gpuUuid;
	openMonitor = prefs.monitor;
	padRebind = -1;
	padRejectNote.clear();
	gos::gamepad::g_capturing = false;
	joyRebind = -1;
	gos::joystick::g_capturing = false;
	openOpts = mc2::options::current();   // the values the screen opened with: the apply tags show against them, CANCEL puts them back
	openToggles = toggles;
}

void OptionsGraphics::cancelCapture()
{
	padRebind = -1;
	gos::gamepad::g_capturing = false;
	joyRebind = -1;
	gos::joystick::g_capturing = false;
}
// CANCEL: the Toggles (applied only on ACCEPT) and the live options go back to what the screen opened with, so a preset applied and
// cancelled leaves the opening preset, not Custom. The file itself is put back by OptionsXScreen.
void OptionsGraphics::cancel()
{
	padRebind = -1;
	gos::gamepad::g_capturing = false;
	joyRebind = -1;
	gos::joystick::g_capturing = false;
	toggles = openToggles;
	if (!(mc2::options::current() == openOpts))
		publishGraphics(openOpts);
}
void OptionsGraphics::end()
{
	padRebind = -1;
	gos::gamepad::g_capturing = false;
	joyRebind = -1;
	gos::joystick::g_capturing = false;
	prefs.pilotVideos = toggles.pilotVideos;
	prefs.useHighObjectDetail = toggles.highObjectDetail;
	prefs.useShadows = toggles.objectShadows;
	prefs.useNonWeaponEffects = toggles.nonWeaponFx;
	prefs.asyncMouse = toggles.hardwareMouse;
	prefs.captions = toggles.captions;
	prefs.alertPings = toggles.alertPings;
	prefs.autoPauseUnderAttack = toggles.autoPauseUnderAttack;
	prefs.autoPauseObjective = toggles.autoPauseObjective;
	prefs.slowSpeeds = toggles.slowSpeeds;
	prefs.waypointToggle = toggles.waypointToggle;
	prefs.scrollSpeedMult = toggles.scrollSpeed;
	prefs.zoomSpeedMult = toggles.zoomSpeed;
	prefs.fullScreen = fullScreenSel;

	int sel = resolutionList.GetSelectedItem();
	sizePicked = sel > -1 && mc2::earlycfg::selectionIsPick(sel, shownIndex);
	if ( sel > -1 )
	{
		long actualSel = -1;
		gosASSERT( sel < numResolutionModes );
        // A size the player changes here is a deliberate pick: it carries the mark, so a chosen 800x600 stays and is not read as the old default.
        // Only a selection that moved off the entry the screen showed is a pick (a fresh install shows desktop size, a v0.4-beta file its 800x600):
        // accepting the screen as it opened writes no size, and choosing the listed 800x600 of a fresh install is a pick.
        prefs.selectResolution(sel, shownIndex, resolutionModes[sel].xRes, resolutionModes[sel].yRes);
        const auto& selectedResolution = resolutionModes[sel];
        if (sizePicked && selectedResolution.bitDepth > 0)
            prefs.bitDepth = selectedResolution.bitDepth;

        /*
		for ( int i = IDS_RESOLUTION0; i < IDS_RESOLUTION9 + 1; i++ )
		{
			if (availableMode[i-IDS_RESOLUTION0])
				actualSel++;

			if (actualSel == sel)
			{
				switch (resModes[i-IDS_RESOLUTION0].xRes)
				{
					case 640:
						prefs.resolution = 0;
						break;

					case 800:
						prefs.resolution = 1;
						break;
	
					case 1024:
						prefs.resolution = 2;
						break;

					case 1280:
						prefs.resolution = 3;
						break;

					case 1600:
						prefs.resolution = 4;
						break;
				}

				switch (resModes[i-IDS_RESOLUTION0].bitDepth)
				{
					case 16:
						prefs.bitDepth = 0;
						break;
	
					case 32:
						prefs.bitDepth = 1;
						break;
				}

				break;
			}
		}
        */
	}

	// The list stays alive until the screen is destroyed: if ACCEPT cannot write options.cfg the page stays open and a retry needs it.
	// The Video card list index is no longer written into Rasterizer (the file keeps its old line); only Vulkan's one adapter exists.
}
void OptionsGraphics::reset(const CPrefs& newPrefs)
{
	
	toggles.pilotVideos = newPrefs.pilotVideos;
	toggles.highObjectDetail = newPrefs.useHighObjectDetail;
	toggles.objectShadows = newPrefs.useShadows;
	toggles.nonWeaponFx = newPrefs.useNonWeaponEffects;
	toggles.hardwareMouse = newPrefs.asyncMouse;
	toggles.captions = newPrefs.captions;
	toggles.alertPings = newPrefs.alertPings;
	toggles.autoPauseUnderAttack = newPrefs.autoPauseUnderAttack;
	toggles.autoPauseObjective = newPrefs.autoPauseObjective;
	toggles.slowSpeeds = newPrefs.slowSpeeds;
	toggles.waypointToggle = newPrefs.waypointToggle;
	toggles.scrollSpeed = newPrefs.scrollSpeedMult;
	toggles.zoomSpeed = newPrefs.zoomSpeedMult;
	fullScreenSel = newPrefs.fullScreen;

    int index{ -1 };
    const auto shown = mc2::earlycfg::effectivePick(newPrefs.resolutionX, newPrefs.resolutionY, newPrefs.resolutionPicked, desktopW, desktopH, newPrefs.fullScreen);
    int shownW = static_cast<int>(shown.w), shownH = static_cast<int>(shown.h);
    float drawW = 0.f, drawH = 0.f;
    if (GuiRuntime::GetDisplaySize(drawW, drawH) && drawW > 0.f && drawH > 0.f) { shownW = static_cast<int>(drawW); shownH = static_cast<int>(drawH); }
    for (int i{}; i < numResolutionModes; ++i) {
        if( resolutionModes[i].xRes == shownW &&
            resolutionModes[i].yRes == shownH ) {
            index = i;
            break;
        }
    }

    if(index==-1 && desktopW > 0) {
        // The saved size is not offered here (bigger than the display): show the size the game actually runs at.
        std::vector<mc2::displayfit::Mode> offered;
        for(int i=0;i<numResolutionModes;++i) offered.push_back({resolutionModes[i].xRes, resolutionModes[i].yRes, resolutionModes[i].bitDepth});
        const auto pick = mc2::displayfit::chooseStartup(shownW, shownH, offered, desktopW, desktopH);
        shownW = pick.w; shownH = pick.h;
        for(int i=0;i<numResolutionModes;++i)
            if(resolutionModes[i].xRes == pick.w && resolutionModes[i].yRes == pick.h) { index = i; break; }
    }
    if (index == -1 && shownW > 0 && shownH > 0) {
        resolutionModes[numResolutionModes].xRes = shownW;
        resolutionModes[numResolutionModes].yRes = shownH;
        resolutionModes[numResolutionModes].bitDepth = newPrefs.bitDepth;
        resolutionModesStr[numResolutionModes] = std::make_unique_for_overwrite<char[]>(256);
        S_snprintf(resolutionModesStr[numResolutionModes].get(), 256, "%dx%d", shownW, shownH);
        resolutionList.AddItem(resolutionModesStr[numResolutionModes].get(), 0xffffffff);
        index = numResolutionModes++;
    }
    shownIndex = index;   // -1: no entry is the size in effect, so any selection (entry 0 too) is a deliberate pick
    resolutionList.SelectItem(index);   // -1: nothing highlighted, so an unchanged ACCEPT saves nothing and the player's own click is the pick

    /*
	if (availableMode[1])
	{
		resolutionList.SelectItem( newPrefs.resolution * 2 + newPrefs.bitDepth );
	}
	else	//Assume there are no 32-bit modes available.  Not ideal, but all we can do
	{
		resolutionList.SelectItem( newPrefs.resolution );
	}
    */
}

//*************************************************************************************************

//////////////////////////////////////////////

// Audio, Gameplay and Hotkeys on a small screen (1567): text and controls grow to the graphics rows' readable sizes; the rects move in the defs
// page, which draws AND hit-tests them, so a click lands on what is drawn. A larger window restores the authored rects (pixel for pixel).
namespace {
namespace rl = mc2::options::gfxpanel::layout;

struct SmallPage { float kx = 1.f, ky = 1.f, uiS = 1.f; int unitW = 0, unitH = 0; bool isSmall = false; float drawW = 0.f, drawH = 0.f; };

// The DEFAULT button of all three pages is page-local (449,254,150,32) and never moves: it gives the page scale.
SmallPage smallPageOf(LogisticsScreen& scr, const char* resetKey)
{
	SmallPage p;
	float rx, ry, rw, rh;
	if (!scr.getDefsElementScreenRect(resetKey, rx, ry, rw, rh) || rw <= 0.f || rh <= 0.f)
		return p;
	p.kx = rw / 150.f; p.ky = rh / 32.f;
	float drawW = 0.f, drawH = 0.f;
	const float drawableH = GuiRuntime::GetDisplaySize(drawW, drawH) && drawH > 0.f ? drawH : static_cast<float>(Environment.screenHeight);
	p.uiS = rl::smallScreenScale(drawableH, p.ky);
	p.isSmall = p.uiS > 1.f;
	p.unitW = rl::unitsFor(rl::kClickPx, p.kx);
	p.unitH = rl::unitsFor(rl::kClickPx, p.ky);
	p.drawW = drawW; p.drawH = drawH;
	return p;
}

// Moves one element (or its text rect) from its authored rect.
template <class F>
void relayout(LogisticsScreen& scr, const std::string& key, bool textRect, F&& f)
{
	long x, y, w, h;
	if (!scr.getDefsElementBaseRect(key, x, y, w, h, textRect))
		return;
	const rl::IRect r = f(rl::IRect{static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h)});
	scr.setDefsElementRect(key, r.x, r.y, r.w, r.h, textRect);
}
// A text rect tall enough for the readable font.
rl::IRect taller(rl::IRect r, int h) { r.y -= (h - r.h) / 2; r.h = h; return r; }

struct PageLayoutCache {
	bool valid = false, pageSmall = false;
	float kx = 0.f, ky = 0.f, uiS = 0.f, drawW = 0.f, drawH = 0.f;
	int unitW = 0, unitH = 0, textScale = 0;
	long screenW = 0, screenH = 0;
	bool hasStamp = false;
	std::string stampKey;
	long stampX = 0, stampY = 0, stampW = 0, stampH = 0;
	long baseX = 0, baseY = 0, baseW = 0, baseH = 0;
};

const char* const kAudioStampKeys[] = { "game.mcl_optionsaudio.slider.master_digital", "game.mcl_optionsaudio.button.master_digital_low_vol" };
const char* const kGamePlayStampKeys[] = { "game.mcl_optionsgameplay.button.ai", "game.mcl_optionsgameplay.button.difficulty_level_radio_green" };
const char* const kHotKeysStampKeys[] = { "game.mcl_optionshotkeys.text.command_header", "game.mcl_optionshotkeys.text.hotkey_header" };

bool layoutCacheNeeds(LogisticsScreen& scr, PageLayoutCache& c, const SmallPage& p)
{
	if (!scr.hasDefsUiPage()) { c.valid = false; return false; }
	const int ts = mc2::options::current().textScale;
	if (!c.valid || c.pageSmall != p.isSmall || c.kx != p.kx || c.ky != p.ky || c.uiS != p.uiS ||
		c.unitW != p.unitW || c.unitH != p.unitH || c.drawW != p.drawW || c.drawH != p.drawH ||
		c.screenW != Environment.screenWidth || c.screenH != Environment.screenHeight || c.textScale != ts)
		return true;
	if (!c.hasStamp)
		return false;
	long x = 0, y = 0, w = 0, h = 0, bx = 0, by = 0, bw = 0, bh = 0;
	return !scr.getDefsElementPageRect(c.stampKey, x, y, w, h) ||
		!scr.getDefsElementBaseRect(c.stampKey, bx, by, bw, bh) ||
		x != c.stampX || y != c.stampY || w != c.stampW || h != c.stampH ||
		bx != c.baseX || by != c.baseY || bw != c.baseW || bh != c.baseH;
}

template <int N>
void rememberLayout(LogisticsScreen& scr, PageLayoutCache& c, const SmallPage& p, const char* const (&stampKeys)[N])
{
	c = PageLayoutCache{};
	c.valid = true;
	c.pageSmall = p.isSmall;
	c.kx = p.kx; c.ky = p.ky; c.uiS = p.uiS;
	c.unitW = p.unitW; c.unitH = p.unitH;
	c.drawW = p.drawW; c.drawH = p.drawH;
	c.screenW = Environment.screenWidth; c.screenH = Environment.screenHeight;
	c.textScale = mc2::options::current().textScale;
	for (const char* key : stampKeys)
	{
		long bx = 0, by = 0, bw = 0, bh = 0, x = 0, y = 0, w = 0, h = 0;
		if (!scr.getDefsElementBaseRect(key, bx, by, bw, bh) || !scr.getDefsElementPageRect(key, x, y, w, h))
			continue;
		if (x != bx || y != by || w != bw || h != bh)
		{
			c.hasStamp = true;
			c.stampKey = key;
			c.stampX = x; c.stampY = y; c.stampW = w; c.stampH = h;
			c.baseX = bx; c.baseY = by; c.baseW = bw; c.baseH = bh;
			break;
		}
	}
}
}   // namespace

void OptionsAudio::init(long xOffset, long yOffset)
{
	getButton( MSG_RESET )->setMessageOnRelease();

	for ( int i = 0; i < buttonCount; i++ )
	{
		if ( buttons[i].getID() != MSG_RESET )
		{
			buttons[i].setParent( nullptr );
		}
	}
	move( xOffset, yOffset );

	for (int i = 0; i < buttonCount; i++ )
	{
		buttons[i].setPressFX( LOG_VIDEOBUTTONS );
		buttons[i].setHighlightFX( LOG_DIGITALHIGHLIGHT );
		buttons[i].setDisabledFX( LOG_WRONGBUTTON );

	}

	for (int i = 0; i < 5; i++ )
	{
		scrollBars[i].init( &buttons[i * 2], &buttons[i * 2 + 1], &buttons[i + 11] );
		addChild( &scrollBars[i] );
		scrollBars[i].move( -x(), -y() );
		scrollBars[i].SetScrollMax( 255 );
	}

	helpTextArrayID = 15;
	
}

int		OptionsAudio::handleMessage( unsigned long message, unsigned long fromWho )
{
	if ( fromWho == MSG_RESET )
		reset(originalSettings);

	return 1;
}

// The two rows the legacy audio page has no art for, drawn the way the graphics panel draws its rows (page-local 385,52 .. 600,150).
void OptionsAudio::drawExtraRows()
{
	if (!ImGui::GetCurrentContext())
		return;
	float rx, ry, rw, rh;
	if (!getDefsElementScreenRect("game.mcl_optionsaudio.button.reset_button", rx, ry, rw, rh) || rw <= 0.f || rh <= 0.f)
		return;
	const float kx = rw / 150.f, ky = rh / 32.f;   // the reset button is page-local (449,254,150,32)
	const float px = rx - 449.f * kx, py = ry - 254.f * ky;
	const SmallPage sp = smallPageOf(*this, "game.mcl_optionsaudio.button.reset_button");
	const float fontReq = sp.isSmall ? static_cast<float>(rl::pageFontPx(11, ky, sp.uiS)) : 11.f * ky;
	const float padY = sp.isSmall ? std::max(5.f * ky, (rl::kClickPx - fontReq) * 0.5f) : 5.f * ky;   // a row is at least 27 px
	const ImVec4 amber(1.f, 0.54f, 0.f, 1.f), amberDim(1.f, 0.54f, 0.f, 0.75f), clear(0.f, 0.f, 0.f, 0.f);
	ImGui::SetNextWindowPos(ImVec2(px + 385.f * kx, py + 32.f * ky));
	ImGui::SetNextWindowSize(ImVec2(215.f * kx, 220.f * ky));   // tall enough for a stacked label above each list at a large text size; it ends above DEFAULT
	ImGui::PushStyleColor(ImGuiCol_WindowBg, clear);
	ImGui::PushStyleColor(ImGuiCol_Text, amber);
	ImGui::PushStyleColor(ImGuiCol_FrameBg, clear);   // the MC2 art (mcui::) is the frame
	ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, clear);
	ImGui::PushStyleColor(ImGuiCol_FrameBgActive, clear);
	ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.41f, 0.44f, 0.48f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_Button, clear);
	ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.f, 0.f, 0.f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.f, 0.18f, 0.33f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.f, 0.26f, 0.46f, 1.f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2.f * kx, 2.f * ky));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.f * kx, padY));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.f * kx, 27.f * ky));
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0.f);
	if (ImGui::Begin("##options_audio_extra", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus))
	{
		ImFont* const font = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", static_cast<int>(fontReq)));
		ImGui::PushFont(font);
		const float labelW = std::max(70.f * kx, ImGui::CalcTextSize("Output device").x + 8.f * kx);
		const float right = ImGui::GetContentRegionMax().x, tagW = ImGui::CalcTextSize("restart").x + 6.f * kx;
		// Beside the label while a list can still show "System default", its arrow and the restart tag; otherwise the label sits above the list.
		const bool stack = right - labelW < ImGui::CalcTextSize("System default").x + ImGui::GetFrameHeight() + 6.f * kx + tagW;
		const float comboW = right - (stack ? ImGui::GetCursorPosX() : labelW);
		if (stack) ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.f * kx, 4.f * ky));
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("In background");
		if (!stack) ImGui::SameLine(labelW);
		ImGui::SetNextItemWidth(comboW);
		if (mcui::comboOpen("##bg", prefs.audioInBackground == 1 ? "Mute" : "Play", 0.f, font))
		{
			if (ImGui::Selectable("Play", prefs.audioInBackground != 1)) prefs.audioInBackground = 0;
			if (ImGui::Selectable("Mute", prefs.audioInBackground == 1)) prefs.audioInBackground = 1;
			mcui::comboClose();
		}
		gosAudio_SetBackgroundMute(prefs.audioInBackground == 1);   // live: alt-tab mutes at once
		if (stack) ImGui::Dummy(ImVec2(1.f, 12.f * ky));
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Output device");
		const bool differs = openDevice != prefs.audioDevice;
		if (stack && differs) { ImGui::SameLine(right - tagW); ImGui::TextColored(amberDim, "restart"); }   // beside the label
		if (!stack) ImGui::SameLine(labelW);
		ImGui::SetNextItemWidth(comboW - (differs && !stack ? tagW : 0.f));
		if (mcui::comboOpen("##dev", prefs.audioDevice[0] ? prefs.audioDevice : "System default", 0.f, font))
		{
			if (ImGui::Selectable("System default", prefs.audioDevice[0] == '\0')) prefs.audioDevice[0] = '\0';
			for (const std::string& n : deviceNames)
				if (ImGui::Selectable(n.c_str(), n == prefs.audioDevice)) std::snprintf(prefs.audioDevice, sizeof(prefs.audioDevice), "%s", n.c_str());
			mcui::comboClose();
		}
		if (differs && !stack) { ImGui::SameLine(0.f, 4.f * kx); ImGui::AlignTextToFramePadding(); ImGui::TextColored(amberDim, "restart"); }
		if (stack) ImGui::PopStyleVar();
		ImGui::PopFont();
	}
	listOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
	ImGui::End();
	// Each volume as a number that can be typed, right of its HIGH label.
	static const char* const kVolume[5][2] = { { "slider.master_digital", "text.high_for_master_digital_volume" }, { "slider.music", "text.high_for_music_vol" },
		{ "slider.sfx", "text.high_for_sfx_vol" }, { "slider.radio", "text.high_for_radio" }, { "slider.computer_message", "text.high_for_computer" } };
	ImGui::PushFont(static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", static_cast<int>(fontReq))));
	const float numberW = std::max(40.f * kx, ImGui::CalcTextSize("100%").x + 14.f), numberH = ImGui::GetFrameHeight();
	static int rawBefore[5];   // the exact volume from before a typed entry (0..255 is finer than whole percent)
	for (int k = 0; k < 5; ++k)
	{
		const auto& [slider, label] = kVolume[k];
		const std::string pre = "game.mcl_optionsaudio.";
		float lx, ly, lw, lh;
		if (!getDefsElementScreenRect(pre + label, lx, ly, lw, lh)) continue;
		ImGui::SetNextWindowPos(ImVec2(px + 306.f * kx, ly + (lh - numberH) * 0.5f - 2.f * ky));
		ImGui::SetNextWindowSize(ImVec2(numberW + 4.f * kx, numberH + 4.f * ky));
		if (ImGui::Begin((std::string("##volume_") + slider).c_str(), nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus))
		{
			if (!mcui::typing()) rawBefore[k] = getDefsSliderValue(pre + slider);
			const float now = std::round(getDefsSliderValue(pre + slider) * 100.f / 255.f);
			float percent = now;
			if (mcui::number("##n", &percent, 0.f, 100.f, (std::to_string(static_cast<int>(now)) + "%").c_str(), numberW))
				setDefsSliderValue(pre + slider, percent == std::round(rawBefore[k] * 100.f / 255.f) ? rawBefore[k] : static_cast<int>(std::lround(percent * 255.f / 100.f)));
		}
		ImGui::End();
	}
	ImGui::PopFont();
	ImGui::PopStyleVar(7);
	ImGui::PopStyleColor(10);
}

static void layoutAudioPage(LogisticsScreen& scr)
{
	const SmallPage p = smallPageOf(scr, "game.mcl_optionsaudio.button.reset_button");
	if (!p.isSmall) { scr.restoreDefsElementRects(); return; }
	static const char* const kRow[5] = { "master_digital", "music", "sfx", "radio", "computer_message" };
	static const char* const kBar[5] = { "master_volume", "music_volume", "sfx_volume", "radio_volume", "computer_message_volume" };
	static const char* const kLabel[5] = { "master_digital_volume", "music_volume", "sfx_volume", "radio_volume", "computer_volume" };
	static const char* const kLow[5] = { "low_for_master_digital_volume", "low_for_music_vol", "low_for_sfx_vol", "low_for_radio", "low_for_computer" };
	static const char* const kHigh[5] = { "high_for_master_digital_volume", "high_for_music_vol", "high_for_sfx_vol", "high_for_radio", "high_for_computer" };
	const std::string pre = "game.mcl_optionsaudio.";
	for (int i = 0; i < 5; ++i)
	{
		rl::IRect lo{}, hi{};
		relayout(scr, pre + "button." + kRow[i] + "_low_vol", false, [&](rl::IRect r) { return lo = rl::growTo(r, p.unitW, p.unitH, -1); });
		relayout(scr, pre + "button." + kRow[i] + "_high_vol", false, [&](rl::IRect r) { return hi = rl::growTo(r, p.unitW, p.unitH, 1); });
		relayout(scr, pre + "slider." + kRow[i], false, [&](rl::IRect r) { return rl::growTo(r, 0, p.unitH); });
		relayout(scr, pre + "image." + kBar[i] + "_slider_bar", false, [&](rl::IRect r) { r = rl::growTo(r, 0, p.unitH); r.w = hi.x + hi.w - lo.x + 1; r.x = lo.x - 1; return r; });
		relayout(scr, pre + "text." + kLabel[i], false, [&](rl::IRect r) { return taller(r, p.unitH - 2); });
		relayout(scr, pre + "text." + kLow[i], false, [&](rl::IRect r) { r = taller(r, p.unitH - 2); r.w = lo.x - r.x - 2; return r; });
		relayout(scr, pre + "text." + kHigh[i], false, [&](rl::IRect r) { r = taller(r, p.unitH - 2); r.x = hi.x + hi.w + 2; return r; });
	}
}

void OptionsAudio::render()
{
	static PageLayoutCache cache;
	const SmallPage p = smallPageOf(*this, "game.mcl_optionsaudio.button.reset_button");
	if (layoutCacheNeeds(*this, cache, p))
	{
		layoutAudioPage(*this);
		rememberLayout(*this, cache, p, kAudioStampKeys);
	}
	LogisticsScreen::render();
	if ( hasDefsUiPage() )
		drawExtraRows();

	if ( !hasDefsUiPage() )
	{
		for (auto & scrollBar : scrollBars)
			scrollBar.render();
	}
}

void OptionsAudio::update()
{
	LogisticsScreen::update();

	//Lets update these on the fly so they can hear how much better it sounds.
	if ( hasDefsUiPage() )
	{
		prefs.DigitalMasterVolume = getDefsSliderValue( "game.mcl_optionsaudio.slider.master_digital" );
		prefs.MusicVolume         = getDefsSliderValue( "game.mcl_optionsaudio.slider.music" );
		prefs.sfxVolume           = getDefsSliderValue( "game.mcl_optionsaudio.slider.sfx" );
		prefs.RadioVolume         = getDefsSliderValue( "game.mcl_optionsaudio.slider.radio" );
		prefs.BettyVolume         = getDefsSliderValue( "game.mcl_optionsaudio.slider.computer_message" );
	}
	else
	{
		for (auto & scrollBar : scrollBars)
			scrollBar.update();

		prefs.DigitalMasterVolume = scrollBars[0].GetScrollPos();
		prefs.MusicVolume = scrollBars[1].GetScrollPos();
		prefs.sfxVolume = scrollBars[2].GetScrollPos();
		prefs.RadioVolume = scrollBars[3].GetScrollPos();
		prefs.BettyVolume = scrollBars[4].GetScrollPos();
	}

	if (soundSystem)
	{
		soundSystem->setDigitalMasterVolume(prefs.DigitalMasterVolume);
		soundSystem->setSFXVolume(prefs.sfxVolume);
		soundSystem->setRadioVolume(prefs.RadioVolume);
		soundSystem->setMusicVolume(prefs.MusicVolume);
		soundSystem->setBettyVolume(prefs.BettyVolume);
	}
}

void OptionsAudio::begin()
{
	helpTextArrayID = 15;
	deviceNames = gosAudio_PlaybackDeviceNames();
	openDevice = prefs.audioDevice;
	reset(prefs);

}
void OptionsAudio::end()
{
	// The defs page moves its own sliders; the legacy scroll bars keep the opening values.
	if ( hasDefsUiPage() )
	{
		prefs.DigitalMasterVolume = getDefsSliderValue( "game.mcl_optionsaudio.slider.master_digital" );
		prefs.MusicVolume         = getDefsSliderValue( "game.mcl_optionsaudio.slider.music" );
		prefs.sfxVolume           = getDefsSliderValue( "game.mcl_optionsaudio.slider.sfx" );
		prefs.RadioVolume         = getDefsSliderValue( "game.mcl_optionsaudio.slider.radio" );
		prefs.BettyVolume         = getDefsSliderValue( "game.mcl_optionsaudio.slider.computer_message" );
		return;
	}
	prefs.DigitalMasterVolume = scrollBars[0].GetScrollPos();
	prefs.MusicVolume = scrollBars[1].GetScrollPos();
	prefs.sfxVolume = scrollBars[2].GetScrollPos();
	prefs.RadioVolume = scrollBars[3].GetScrollPos();
	prefs.BettyVolume = scrollBars[4].GetScrollPos();


}
void OptionsAudio::reset(const CPrefs& newPrefs)
{
	scrollBars[0].SetScrollPos( newPrefs.DigitalMasterVolume );
	scrollBars[1].SetScrollPos( newPrefs.MusicVolume );
	scrollBars[2].SetScrollPos( newPrefs.sfxVolume );
	scrollBars[3].SetScrollPos( newPrefs.RadioVolume );
	scrollBars[4].SetScrollPos( newPrefs.BettyVolume );

	// Seed the ImGui sliders from prefs (begin() routes through here, as does the
	// DEFAULT button). The user's drag is read back in update().
	if ( hasDefsUiPage() )
	{
		setDefsSliderValue( "game.mcl_optionsaudio.slider.master_digital", newPrefs.DigitalMasterVolume );
		setDefsSliderValue( "game.mcl_optionsaudio.slider.music",            newPrefs.MusicVolume );
		setDefsSliderValue( "game.mcl_optionsaudio.slider.sfx",              newPrefs.sfxVolume );
		setDefsSliderValue( "game.mcl_optionsaudio.slider.radio",            newPrefs.RadioVolume );
		setDefsSliderValue( "game.mcl_optionsaudio.slider.computer_message", newPrefs.BettyVolume );
	}


}

//////////////////////////////////////////////
void OptionsGamePlay::restorePreview()
{
	camera.setMech( "Bushwacker", rects[36].getColor(), rects[37].getColor(), rects[37].getColor() );
	camera.setFramedPose( 0.9f, -35.f, 15.f );
}

void OptionsGamePlay::resetCamera()
{
	//Do NOT setup a camera in mission.
	// A.  We don't need it cause the option is greyed out.
	// B.  It creates a mech which will NOT be deleted until we
	// come back to logistics, at which point, THESE heaps will be gone!!
	// Then, CRASH!
	colorPanelOpen = false;
	colorHexEditing = false;
	if ( mission && strlen( mission->getMissionFileName() ) )
	{
	}
	else
	{
		camera.setMech( nullptr );
	}
}

void OptionsGamePlay::init(long xOffset, long yOffset)
{

	camera.init(rects[3].globalX() + xOffset, rects[3].globalY() + yOffset,
		rects[3].globalRight() + xOffset, rects[3].globalBottom() + yOffset);

	camera.setInMission();

	getButton( MSG_BASE )->press( true );
	getButton( MSG_ACCENT )->press( 0 );

	for ( int i = 0; i < buttonCount; i++ )
	{
		buttons[i].setPressFX( LOG_VIDEOBUTTONS );
		buttons[i].setHighlightFX( LOG_DIGITALHIGHLIGHT );
		buttons[i].setDisabledFX( LOG_WRONGBUTTON );

	}

	move( xOffset, yOffset );

	helpTextArrayID = 2;
	
}

int		OptionsGamePlay::handleMessage( unsigned long message, unsigned long fromWho )
{
	if (fromWho == 408 && !MPlayer && !mc2::net::active()) {
		aiChoice = (aiChoice + 1) % 6;
		if (aiChoice == 1 && !mc2::brainpolicy::profileInstalled()) aiChoice = 2;   // Magic Enhanced needs its installed profile
		setDefsElementText("game.mcl_optionsgameplay.button.ai", aiButtonText(aiChoice));
		return 1;
	}
	if ( fromWho >= MSG_GREEN && fromWho < MSG_ELITE+1 )
	{
		for ( int i = MSG_GREEN; i < MSG_ELITE+1; i++ )
		{
			getButton( i )->press( 0 );
		}

		getButton( fromWho )->press( true );
	}

	switch( fromWho )
	{
		case MSG_RESET:
			reset(originalSettings);
			break;

		case MSG_BASE:
		case MSG_ACCENT:
			getButton( MSG_BASE )->press( 0 );
			getButton( MSG_ACCENT )->press( 0 );
			getButton( fromWho )->press( true );
			break;

		case MSG_UNLIMITED_AMMO:
			getButton( MSG_UNLIMITED_AMMO )->press( !getButton( MSG_UNLIMITED_AMMO )->isPressed() );
			break;

		case MSG_LEFT_CLICK:
			getButton( MSG_LEFT_CLICK )->press( !getButton( MSG_LEFT_CLICK )->isPressed() );
			break;
	}

	return 1;
}

// Gameplay: rows of 27 px, check and radio boxes with a row-high click area, swatches 27 px wide (the legacy rects take the same width, they
// hit-test the colour pick), the AI button inside the page (it overlapped the help box).
void OptionsGamePlay::layoutSmallPage()
{
	const SmallPage p = smallPageOf(*this, "game.mcl_optionsgameplay.button.reset_button");
	if (!p.isSmall) { restoreDefsElementRects(); }
	const std::string pre = "game.mcl_optionsgameplay.";
	const int g = std::max(12, rl::unitsFor(20.f, p.ky));   // check / radio glyph: 20 px
	const int pitch = std::max(20, p.unitH);
	static const char* const kRadio[4] = { "green", "regular", "veteran", "elite" };
	if (p.isSmall)
	{
		for (int j = 0; j < 4; ++j)
		{
			const std::string k = pre + "button.difficulty_level_radio_" + kRadio[j];
			relayout(*this, k, false, [&](rl::IRect r) { r.y += j * (pitch - 20); return rl::growTo(r, g, g); });
			relayout(*this, k, true, [&](rl::IRect r) { r.y += j * (pitch - 20); return rl::growTo(r, 0, p.unitH); });
		}
		for (const char* c : { "check_box_unlimited_ammo", "check_box_left_click_right_click" })
		{
			relayout(*this, pre + "button." + c, false, [&](rl::IRect r) { return rl::growTo(r, g, g); });
			relayout(*this, pre + "button." + c, true, [&](rl::IRect r) { return rl::growTo(r, 0, p.unitH); });
		}
		relayout(*this, pre + "text.difficulty_level_header_for_radio_buttons", false, [&](rl::IRect r) { return taller(r, p.unitH - 2); });
		relayout(*this, pre + "text.unit_colors_header_for_color_picker", false, [&](rl::IRect r) { return taller(r, p.unitH - 2); });
	}
	// Under the check boxes, above the unit colours, at every size (the authored y = 290 crossed the help box at 1920x1080 and up).
	relayout(*this, pre + "button.ai", false, [&](rl::IRect r) { r.y = 84; return r; });
	relayout(*this, pre + "button.ai", true, [&](rl::IRect r) { r.y = 84; return r; });
	for (int i = 0; i < 32; ++i)
	{
		char k[96];
		std::snprintf(k, sizeof(k), "game.mcl_optionsgameplay.rect.color_rect_row_%d_col%d", i / 8 + 1, i % 8 + 1);
		long x, y, w, h;
		if (!getDefsElementBaseRect(k, x, y, w, h)) continue;
		const long nw = p.isSmall ? rl::swatchWidth(static_cast<int>(w), p.unitW) : w;
		if (p.isSmall) setDefsElementRect(k, x, y, nw, h);
		if (rects[4 + i].width() != static_cast<float>(nw)) rects[4 + i].resize(nw, h);
	}
}

namespace {
inline int colorChan(long c, int shift) { return static_cast<int>((static_cast<unsigned long>(c) >> shift) & 0xff); }
inline ImU32 colorToImU32(long c) { return IM_COL32(colorChan(c, 16), colorChan(c, 8), colorChan(c, 0), 255); }
inline long rgbToColor(float r, float g, float b)
{
	const auto ch = [](float v) { return static_cast<long>(std::lround(std::clamp(v, 0.f, 1.f) * 255.f)); };
	return 0xff000000L | (ch(r) << 16) | (ch(g) << 8) | ch(b);
}
inline long hsvToColor(const float hsv[3])
{
	float r = 0.f, g = 0.f, b = 0.f;
	ImGui::ColorConvertHSVtoRGB(hsv[0], hsv[1], hsv[2], r, g, b);
	return rgbToColor(r, g, b);
}
inline void colorToHsv(long c, float hsv[3], const float* keep)
{
	const float r = colorChan(c, 16) / 255.f, g = colorChan(c, 8) / 255.f, b = colorChan(c, 0) / 255.f;
	float h = 0.f, s = 0.f, v = 0.f;
	ImGui::ColorConvertRGBtoHSV(r, g, b, h, s, v);
	if (keep) {
		if (s <= 0.0001f || v <= 0.0001f) h = keep[0];
		if (v <= 0.0001f) s = keep[1];
	}
	hsv[0] = h; hsv[1] = s; hsv[2] = v;
}
}   // namespace

void OptionsGamePlay::hideColorLegacy()
{
	if (colorLegacyHidden)
		return;
	static const char* const kHidden[] = {
		"rect.outline_for_color_picker",
		"rect.base_color_rect_this_changes_depending_on_color_player_selects",
		"rect.accent_color_rect_this_changes_according_to_what_color_player_selects",
		"button.base_color_tab", "button.accent_color_tab"
	};
	const std::string pre = "game.mcl_optionsgameplay.";
	bool any = false;
	for (const char* s : kHidden)
		any |= setDefsElementVisible(pre + s, false);
	for (int i = 0; i < 32; ++i) {
		char k[96];
		std::snprintf(k, sizeof(k), "rect.color_rect_row_%d_col%d", i / 8 + 1, i % 8 + 1);
		any |= setDefsElementVisible(pre + k, false);
	}
	colorLegacyHidden = any;
}

void OptionsGamePlay::applyColorPreview()
{
	if (camera.getObjectAppearance())
		camera.setColors(rects[37].getColor(), rects[37].getColor(), rects[36].getColor());
}

void OptionsGamePlay::openColorPanel()
{
	colorPanelOpen = true;
	colorOpenColor[0] = rects[36].getColor();
	colorOpenColor[1] = rects[37].getColor();
	colorToHsv(colorOpenColor[0], colorHsv[0], nullptr);
	colorToHsv(colorOpenColor[1], colorHsv[1], nullptr);
	colorHexEditing = false;
}

void OptionsGamePlay::cancelColorPanel()
{
	if (!colorPanelOpen)
		return;
	rects[36].setColor(colorOpenColor[0]);
	rects[37].setColor(colorOpenColor[1]);
	colorPanelOpen = false;
	colorHexEditing = false;
	applyColorPreview();
}

void OptionsGamePlay::drawUnitColors()
{
	namespace gl = mc2::options::gfxpanel::layout;
	if (!ImGui::GetCurrentContext())
		return;
	float rx = 0.f, ry = 0.f, rw = 0.f, rh = 0.f;
	if (!getDefsElementScreenRect("game.mcl_optionsgameplay.text.help_text", rx, ry, rw, rh) || rw <= 0.f || rh <= 0.f)
		return;
	const float kx = rw / 505.f, ky = rh / 55.f;
	const float px = rx - 51.f * kx, py = ry - 306.f * ky;
	const gl::Rect reg = gl::kUnitColorsRegion;
	ImGui::SetNextWindowPos(ImVec2(px + reg.x * kx, py + reg.y * ky));
	ImGui::SetNextWindowSize(ImVec2(reg.w * kx, reg.h * ky));
	const ImVec4 amber(1.f, 0.54f, 0.f, 1.f), amberDim(1.f, 0.54f, 0.f, 0.75f), clear(0.f, 0.f, 0.f, 0.f);
	ImGui::PushStyleColor(ImGuiCol_WindowBg, clear);
	ImGui::PushStyleColor(ImGuiCol_Text, amber);
	ImGui::PushStyleColor(ImGuiCol_FrameBg, clear);   // the MC2 art (mcui::) is the frame
	ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, clear);
	ImGui::PushStyleColor(ImGuiCol_FrameBgActive, clear);
	ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.41f, 0.44f, 0.48f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_CheckMark, clear);
	ImGui::PushStyleColor(ImGuiCol_SliderGrab, clear);
	ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, clear);
	ImGui::PushStyleColor(ImGuiCol_Button, clear);
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, clear);
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, clear);
	ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.f, 0.f, 0.f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.f, 0.18f, 0.33f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.f, 0.26f, 0.46f, 1.f));
	ImGui::PushStyleColor(ImGuiCol_Separator, amberDim);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, std::max(4.f * kx, 6.f));
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.f * kx, gl::metrics().framePadY * ky));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.f * kx, 1.5f * ky));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(2.f * kx, 2.f * ky));
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.f);
	ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0.f);
	// Larger text makes the slider frames taller than the row pitch: the rows spread (grow page units per row), the lower controls follow,
	// and the panel scrolls when they no longer fit the region.
	const float textMul = gui_window_policy::textScaleForOption(mc2::options::current().textScale);
	const float estFramePx = gl::colorFramePx(static_cast<float>(gl::uiFontPx(gl::metrics().font, ky)), textMul, gl::metrics().framePadY, ky);
	float grow = colorPanelOpen ? gl::colorRowGrow(estFramePx, ky) : 0.f;
	const bool scrolls = grow > 0.f;
	const bool open = ImGui::Begin("##options_gameplay_colors", nullptr,
		ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
		(scrolls ? 0 : (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) | ImGuiWindowFlags_NoCollapse);
	if (open)
	{
		if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
			!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
			ImGui::SetWindowFocus();
		ImFont* const font = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", gl::uiFontPx(gl::metrics().font, ky)));
		ImGui::PushFont(font);
		ImDrawList* const dl = ImGui::GetWindowDrawList();
		if (colorPanelOpen)
			grow = gl::colorRowGrow(ImGui::GetFrameHeight(), ky);   // the drawn frame (the pushed font and padding), not the estimate
		const float scrollY = ImGui::GetScrollY();
		const auto P = [&](float x, float y) { return ImVec2(px + x * kx, py + y * ky - scrollY); };
		const auto Pfixed = [&](float x, float y) { return ImVec2(px + x * kx, py + y * ky); };
		const auto S = [&](float w, float h) { return ImVec2(w * kx, h * ky); };
		const ImU32 amberU = IM_COL32(255, 138, 0, 255), amberDimU = IM_COL32(255, 138, 0, 115);
		const float lineW = std::max(1.f, kx), fontPx = ImGui::GetFontSize();

		if (!colorPanelOpen)
		{
			const auto drawField = [&](const gl::IRect& r, int tab, const char* label)
			{
				const ImVec2 a = P(static_cast<float>(r.x), static_cast<float>(r.y));
				const ImVec2 b = P(static_cast<float>(r.x + r.w), static_cast<float>(r.y + r.h));
				ImGui::SetCursorScreenPos(a);
				ImGui::PushID(100 + tab);
				const bool clicked = ImGui::InvisibleButton("field", S(static_cast<float>(r.w), static_cast<float>(r.h)), ImGuiButtonFlags_EnableNav);
				const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused();
				ImGui::PopID();
				const bool active = colorTab == tab;
				const mc2::chrome::Box fb{a.x, a.y, b.x - a.x, b.y - a.y};
				mc2::chrome::button(fb, {hovered, false, false, active, focused}, nullptr, 0.f, dl);   // steel bezel; the chosen field carries the amber marks
				dl->AddText(ImVec2(a.x + 4.f * kx, a.y + 3.f * ky), amberU, label);
				// The swatch starts below the caption even when a larger text size makes the caption taller than the authored 13 units.
				const ImVec2 ca(a.x + 4.f * kx, a.y + std::max(16.f * ky, fontPx + 4.f * ky)), cb(b.x - 4.f * kx, b.y - 4.f * ky);
				dl->AddRectFilled(ca, cb, colorToImU32(rects[tab == 0 ? 36 : 37].getColor()));
				dl->AddRect(ca, cb, IM_COL32(0, 0, 0, 140), 0.f, 0, lineW);
				if (clicked)
					colorTab = tab;
			};
			drawField(gl::kBaseField, 0, "BASE COLOR");
			drawField(gl::kStripeField, 1, "STRIPE COLOR");
			long target = rects[colorTab == 0 ? 36 : 37].getColor();
			for (int i = 0; i < 32; ++i)
			{
				const gl::IRect r = gl::swatchRect(i);
				const ImVec2 a = P(static_cast<float>(r.x), static_cast<float>(r.y));
				const ImVec2 b = P(static_cast<float>(r.x + r.w), static_cast<float>(r.y + r.h));
				ImGui::SetCursorScreenPos(a);
				ImGui::PushID(1000 + i);
				const bool clicked = ImGui::InvisibleButton("sw", S(static_cast<float>(r.w), static_cast<float>(r.h)), ImGuiButtonFlags_EnableNav);
				const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused();
				ImGui::PopID();
				const long c = rects[4 + i].getColor();
				dl->AddRectFilled(a, b, colorToImU32(c));
				dl->AddRect(a, b, IM_COL32(0, 0, 0, 120), 0.f, 0, 1.f);
				// The true colour stays; hover, focus and the chosen swatch take the game's corner brackets.
				if (hovered || focused || c == target)
					mc2::chrome::corners({a.x - kx, a.y - ky, b.x - a.x + 2.f * kx, b.y - a.y + 2.f * ky}, dl);
				if (clicked) {
					rects[colorTab == 0 ? 36 : 37].setColor(c);
					target = c;
					applyColorPreview();
				}
			}
			ImGui::SetCursorScreenPos(P(static_cast<float>(gl::kCustomButton.x), static_cast<float>(gl::kCustomButton.y)));
			ImGui::PushID(2000);
			if (mcui::button("CUSTOM COLOR", S(static_cast<float>(gl::kCustomButton.w), static_cast<float>(gl::kCustomButton.h))))
				openColorPanel();
			ImGui::PopID();
		}
		else
		{
			const float low = 4.f * grow;   // page units the controls below the Hex row move down
			const ImVec2 ra = Pfixed(reg.x, reg.y), rb = Pfixed(reg.x + reg.w, reg.y + reg.h);
			mc2::chrome::panel({ra.x, ra.y, rb.x - ra.x, rb.y - ra.y}, dl);   // black field in the steel rails of the Load Map surround
			dl->AddLine(P(reg.x + 4.f, 167.f), P(reg.x + reg.w - 4.f, 167.f), amberDimU, lineW);
			dl->AddLine(P(reg.x + 4.f, 254.f + low), P(reg.x + reg.w - 4.f, 254.f + low), amberDimU, lineW);
			const char* const tabLabel[2] = { "BASE", "STRIPE" };
			for (int t = 0; t < 2; ++t)
			{
				const gl::IRect tr{gl::kColorPanelTab.x + t * gl::kColorPanelTabStep, gl::kColorPanelTab.y, gl::kColorPanelTab.w, gl::kColorPanelTab.h};
				const bool selected = colorTab == t;
				ImGui::SetCursorScreenPos(P(static_cast<float>(tr.x), static_cast<float>(tr.y)));
				ImGui::PushID(300 + t);
				if (mcui::button(tabLabel[t], S(static_cast<float>(tr.w), static_cast<float>(tr.h)), selected))
				{
					if (colorTab != t) {
						colorTab = t;
						colorHexEditing = false;
					}
				}
				ImGui::PopID();
			}
			dl->AddText(P(150.f, gl::kColorPanelTab.y + (gl::kColorPanelTab.h - fontPx / ky) * 0.5f), amberU, "CUSTOM COLOR");

			auto pushPanelColor = [&]()
			{
				rects[colorTab == 0 ? 36 : 37].setColor(hsvToColor(colorHsv[colorTab]));
				applyColorPreview();
			};
			float* const hsv = colorHsv[colorTab];
			const float frameH = ImGui::GetFrameHeight(), innerSp = ImGui::GetStyle().ItemInnerSpacing.x;
			const float svPx = std::max(20.f * ky, std::min(gl::kColorWheel.h * ky, gl::kColorWheel.w * kx - frameH - innerSp));
			const ImVec2 pickPos = P(static_cast<float>(gl::kColorWheel.x), static_cast<float>(gl::kColorWheel.y));
			// ImGui's picker keeps the mathematics and the hit areas; the bezel goes under it and the markers over it (geometry as ColorPicker4 draws it).
			const float wheelOuter = svPx * 0.5f, wheelThick = svPx * 0.08f, wheelInner = wheelOuter - wheelThick;
			const ImVec2 wheelC(pickPos.x + (svPx + frameH) * 0.5f, pickPos.y + svPx * 0.5f);
			const ImU32 steelU = IM_COL32(104, 112, 122, 255);
			dl->AddCircleFilled(wheelC, wheelOuter + 3.f * ky, IM_COL32_BLACK, 48);
			dl->AddCircle(wheelC, wheelOuter + 2.f * ky, steelU, 48, std::max(2.f, 2.5f * ky));
			ImGui::SetCursorScreenPos(pickPos);
			ImGui::SetNextItemWidth(svPx + frameH + innerSp);
			const ImGuiColorEditFlags wheelFlags = ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_InputHSV |
				ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoInputs |
				ImGuiColorEditFlags_NoOptions | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_NoTooltip;
			if (ImGui::ColorPicker3("##wheel", hsv, wheelFlags))
				pushPanelColor();
			{
				dl->AddCircle(wheelC, wheelInner - 0.5f, steelU, 48, std::max(1.5f, 1.5f * ky));
				const auto reticle = [&](ImVec2 c, float r) {   // the game's targeting mark over ImGui's round marker
					dl->AddCircleFilled(c, r + 1.5f, IM_COL32_BLACK, 20);
					dl->AddCircle(c, r, amberU, 20, std::max(1.f, r * 0.2f));
					for (const ImVec2 d : {ImVec2(1.f, 0.f), ImVec2(-1.f, 0.f), ImVec2(0.f, 1.f), ImVec2(0.f, -1.f)})
						dl->AddLine(ImVec2(c.x + d.x * r * 0.4f, c.y + d.y * r * 0.4f), ImVec2(c.x + d.x * r * 1.4f, c.y + d.y * r * 1.4f), amberU, std::max(1.f, r * 0.2f));
				};
				const float ca = std::cos(hsv[0] * 6.2831853f), sa = std::sin(hsv[0] * 6.2831853f);
				const auto rot = [&](float x, float y) { return ImVec2(wheelC.x + x * ca - y * sa, wheelC.y + x * sa + y * ca); };
				const float triR = wheelInner - static_cast<float>(static_cast<int>(svPx * 0.027f));
				const ImVec2 tra = rot(triR, 0.f), trb = rot(triR * -0.5f, triR * -0.866025f), trc = rot(triR * -0.5f, triR * 0.866025f);
				const float s = std::clamp(hsv[1], 0.f, 1.f), v = std::clamp(hsv[2], 0.f, 1.f);
				const ImVec2 lo(trc.x + (tra.x - trc.x) * s, trc.y + (tra.y - trc.y) * s);
				reticle(ImVec2(wheelC.x + ca * (wheelInner + wheelOuter) * 0.5f, wheelC.y + sa * (wheelInner + wheelOuter) * 0.5f), std::max(3.5f, wheelThick * 0.65f));
				reticle(ImVec2(lo.x + (trb.x - lo.x) * (1.f - v), lo.y + (trb.y - lo.y) * (1.f - v)), std::max(3.f, wheelThick * 0.5f));
			}

			const auto sliderRow = [&](int row, const char* label, float& value, float lo, float hi, const char* fmt)
			{
				const float y = static_cast<float>(gl::kColorRowY + row * gl::kColorRowPitch) + row * grow;
				dl->AddText(P(static_cast<float>(gl::kColorControlsX), y + (frameH - fontPx) * 0.5f / ky), amberU, label);
				ImGui::SetCursorScreenPos(P(static_cast<float>(gl::kColorControlsX + gl::kColorLabelW), static_cast<float>(y)));
				const float boxW = ImGui::CalcTextSize("360 deg").x + 14.f;
				ImGui::SetNextItemWidth(static_cast<float>(gl::kColorControlsW - gl::kColorLabelW) * kx - boxW - 4.f * kx);
				ImGui::PushID(500 + row);
				bool changed = mcui::slider("##sv", &value, lo, hi);
				char shown[32];
				std::snprintf(shown, sizeof shown, fmt, static_cast<double>(value));
				ImGui::SameLine(0.f, 4.f * kx);
				changed |= mcui::number("##sn", &value, lo, hi, shown, boxW);
				ImGui::PopID();
				return changed;
			};
			float hueDeg = hsv[0] * 360.f;
			if (sliderRow(0, "HUE", hueDeg, 0.f, 360.f, "%.0f deg")) {
				hsv[0] = hueDeg >= 360.f ? 0.f : std::clamp(hueDeg / 360.f, 0.f, 0.999999f);
				pushPanelColor();
			}
			float satPct = hsv[1] * 100.f;
			if (sliderRow(1, "SATURATION", satPct, 0.f, 100.f, "%.0f%%")) {
				hsv[1] = std::clamp(satPct / 100.f, 0.f, 1.f);
				pushPanelColor();
			}
			float valPct = hsv[2] * 100.f;
			if (sliderRow(2, "BRIGHTNESS", valPct, 0.f, 100.f, "%.0f%%")) {
				hsv[2] = std::clamp(valPct / 100.f, 0.f, 1.f);
				pushPanelColor();
			}

			const long cur = rects[colorTab == 0 ? 36 : 37].getColor();
			if (!colorHexEditing)
				std::snprintf(colorHex, sizeof(colorHex), "%02X%02X%02X", colorChan(cur, 16), colorChan(cur, 8), colorChan(cur, 0));
			const float hexY = static_cast<float>(gl::kColorHexY) + 3.f * grow;
			dl->AddText(P(static_cast<float>(gl::kColorControlsX), hexY + (frameH - fontPx) * 0.5f / ky), amberU, "HEX #");
			ImGui::SetCursorScreenPos(P(static_cast<float>(gl::kColorControlsX + gl::kColorLabelW), hexY));
			ImGui::SetNextItemWidth(static_cast<float>(gl::kColorControlsW - gl::kColorLabelW) * kx);
			ImGui::PushID(77);
			const mc2::chrome::Box hexBox = mcui::nextBox(0.f, 0.f);
			mc2::chrome::edit(hexBox, {mcui::stateOf(hexBox).hot, false, false, false, colorHexEditing}, dl);
			const bool hexChanged = ImGui::InputText("##hex", colorHex, sizeof(colorHex),
				ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase | ImGuiInputTextFlags_AutoSelectAll);
			colorHexEditing = ImGui::IsItemActive();
			ImGui::PopID();
			if (hexChanged && strlen(colorHex) == 6)
			{
				const unsigned long v = strtoul(colorHex, nullptr, 16);
				const float r = ((v >> 16) & 255) / 255.f, g = ((v >> 8) & 255) / 255.f, b = (v & 255) / 255.f;
				float h2 = 0.f, s2 = 0.f, v2 = 0.f;
				ImGui::ColorConvertRGBtoHSV(r, g, b, h2, s2, v2);
				if (s2 > 0.0001f && v2 > 0.0001f) hsv[0] = h2;
				if (v2 > 0.0001f) hsv[1] = s2;
				hsv[2] = v2;
				pushPanelColor();
			}

			dl->AddText(P(static_cast<float>(gl::kColorOldSwatch.x), static_cast<float>(gl::kColorOldLabelY) + low), amberU, "OLD");
			dl->AddText(P(static_cast<float>(gl::kColorNewSwatch.x), static_cast<float>(gl::kColorOldLabelY) + low), amberU, "NEW");
			const gl::IRect sw[2] = { gl::kColorOldSwatch, gl::kColorNewSwatch };
			const long swCol[2] = { colorOpenColor[colorTab], rects[colorTab == 0 ? 36 : 37].getColor() };
			for (int i = 0; i < 2; ++i) {
				const ImVec2 a = P(static_cast<float>(sw[i].x), static_cast<float>(sw[i].y) + low);
				const ImVec2 b = P(static_cast<float>(sw[i].x + sw[i].w), static_cast<float>(sw[i].y + sw[i].h) + low);
				dl->AddRectFilled(a, b, colorToImU32(swCol[i]));
				dl->AddRect(a, b, amberDimU, 0.f, 0, lineW);
			}
			ImGui::SetCursorScreenPos(P(static_cast<float>(gl::kColorOkButton.x), static_cast<float>(gl::kColorOkButton.y) + low));
			ImGui::PushID(400);
			if (mcui::button("OK", S(static_cast<float>(gl::kColorOkButton.w), static_cast<float>(gl::kColorOkButton.h)))) {
				colorPanelOpen = false;
				colorHexEditing = false;
			}
			ImGui::PopID();
			ImGui::SetCursorScreenPos(P(static_cast<float>(gl::kColorCancelButton.x), static_cast<float>(gl::kColorCancelButton.y) + low));
			ImGui::PushID(401);
			if (mcui::button("CANCEL", S(static_cast<float>(gl::kColorCancelButton.w), static_cast<float>(gl::kColorCancelButton.h))))
				cancelColorPanel();
			ImGui::PopID();
			if (scrolls) {   // the extent the scrolling window measures
				ImGui::SetCursorScreenPos(P(static_cast<float>(gl::kColorCancelButton.x), static_cast<float>(gl::kColorCancelButton.y + gl::kColorCancelButton.h + 2) + low));
				ImGui::Dummy(ImVec2(1.f, 1.f));
			}
		}
		ImGui::PopFont();
	}
	ImGui::End();
	ImGui::PopStyleVar(9);
	ImGui::PopStyleColor(16);
}

void OptionsGamePlay::render()
{
	static PageLayoutCache cache;
	const SmallPage p = smallPageOf(*this, "game.mcl_optionsgameplay.button.reset_button");
	if (layoutCacheNeeds(*this, cache, p))
	{
		layoutSmallPage();
		rememberLayout(*this, cache, p, kGamePlayStampKeys);
	}

	const bool guiColors = hasDefsUiPage() && ImGui::GetCurrentContext() != nullptr;
	if (guiColors)
		hideColorLegacy();
	LogisticsScreen::render();

	if (!guiColors)
	{
		long colorToMatch = getButton( MSG_BASE )->isPressed() ?
			rects[36].getColor() : rects[37].getColor();
		for ( int i = 4; i < 36; i++ )
		{
			if ( rects[i].getColor() == colorToMatch )
			{
				GUI_RECT tmp = { rects[i].globalX() - 2,
								rects[i].globalY() - 2,
								rects[i].globalRight() + 1,
								rects[i].globalBottom() + 1 };

				drawEmptyRect( tmp, 0xffffffff, 0xffffffff );
				break;
			}
		}
		rects[37].render();
		rects[36].render();
	}
	else
		drawUnitColors();

	// PREVIEW-FBO-FIXED-800x600-1: composite via real-resolution ratio, same
	// pattern as the other mech-preview cameras (no known defs placement rect
	// for this options-gameplay paint preview).
	{
		// UI-ASPECT-ANCHOR-1: composite onto the 16:9 UI canvas (scale + pad
		// origin), not the full-stretch ratio — full-stretch drew the paint
		// preview at the wrong size/position on wide displays (user report).
		float dw = 0.f, dh = 0.f, sx = 1.f, sy = 1.f, ox = 0.f, oy = 0.f;
		if ( GuiRuntime::GetDisplaySize( dw, dh ) &&
			 Environment.screenWidth > 0 && Environment.screenHeight > 0 )
		{
			int bx = 0, by = 0, bw = 0, bh = 0;
			if ( gos_ComputeUiCanvasBox( static_cast<int>(dw), static_cast<int>(dh), &bx, &by, &bw, &bh ) )
			{
				sx = static_cast<float>(bw) / static_cast<float>(Environment.screenWidth);
				sy = static_cast<float>(bh) / static_cast<float>(Environment.screenHeight);
				ox = static_cast<float>(bx);
				oy = static_cast<float>(by);
			}
			else
			{
				sx = dw / static_cast<float>(Environment.screenWidth);
				sy = dh / static_cast<float>(Environment.screenHeight);
			}
		}
		camera.setPreviewOffscreen( true );
		camera.render();
		camera.drawPreviewToPanel(
			camera.bounds[0] * sx + ox, camera.bounds[1] * sy + oy,
			(camera.bounds[2] - camera.bounds[0]) * sx,
			(camera.bounds[3] - camera.bounds[1]) * sy );
	}

}

void OptionsGamePlay::update()
{
	camera.update();

	LogisticsScreen::update();

	if (colorPanelOpen && gos_GetKeyStatus(KEY_ESCAPE) == KEY_PRESSED && !colorHexEditing && !mcui::typing())
		cancelColorPanel();
	if (hasDefsUiPage() && ImGui::GetCurrentContext() != nullptr)
		return;

	aRect* pRect = getButton( MSG_BASE )->isPressed() ? 
		&rects[36] : &rects[37];

	bool bChanged = 0;
	if ( userInput->isLeftClick() )
	{
		for ( int i = 4; i < 36; i++ )
		{
			if ( rects[i].pointInside( userInput->getMouseX(),
										userInput->getMouseY() ) )
			{
				pRect->setColor( rects[i].getColor() );
				bChanged = 1;
				break;
			}
		}
	}

	if ( bChanged )
	{
		// setColors avoids recreating the mech; parameter order matches
		// what setMech("Bushwacker", rects[36], rects[37], rects[37]) would
		// pass to resetPaintScheme(highlight1, highlight2, baseColor).
		if ( camera.getObjectAppearance() )
			camera.setColors( rects[37].getColor(), rects[37].getColor(), rects[36].getColor() );
		else
		{
			camera.setMech( "Bushwacker", rects[36].getColor(), rects[37].getColor(), rects[37].getColor() );
			camera.setFramedPose( 0.9f, -35.f, 15.f );
		}
	}
}

void OptionsGamePlay::begin()
{
	helpTextArrayID = 2;
	colorTab = 0;
	reset(prefs);
	if (LogisticsData::instance && LogisticsData::instance->campaignChosen && !MPlayer && !mc2::net::active()) {
		aiChoice = LogisticsData::instance->rules().ai;
		setDefsElementText("game.mcl_optionsgameplay.button.ai", aiButtonText(aiChoice));
	}
	aiShownAtBegin = aiChoice;

	//Do NOT setup a camera in mission.
	// A.  We don't need it cause the option is greyed out.
	// B.  It creates a mech which will NOT be deleted until we
	// come back to logistics, at which point, THESE heaps will be gone!!
	// Then, CRASH!
	if ( mission && strlen( mission->getMissionFileName() ) )
	{
	}
	else
	{
		camera.setMech( "Bushwacker", prefs.baseColor, 
			prefs.highlightColor, prefs.highlightColor );
		camera.setFramedPose( 0.9f, -35.f, 15.f );
	}
}

void OptionsGamePlay::end()
{
	if (!MPlayer && !mc2::net::active()) {
		if (aiChoice != aiShownAtBegin)
			prefs.gameRules.ai = aiChoice;   // an untouched ACCEPT in a campaign keeps the remembered AI, not the campaign's
		if (LogisticsData::instance) {
			auto rules = LogisticsData::instance->rules();
			rules.ai = aiChoice;
			LogisticsData::instance->setRules(rules);
		}
	}
	for ( int i  = MSG_GREEN; i < MSG_ELITE + 1; i++ )
	{
		if ( getButton( i )->isPressed() )
			prefs.GameDifficulty = i - MSG_GREEN;
	}

	prefs.baseColor = rects[36].getColor(  );
	prefs.highlightColor = rects[37].getColor( );
	colorPanelOpen = false;
	colorHexEditing = false;

	prefs.useUnlimitedAmmo = getButton( MSG_UNLIMITED_AMMO )->isPressed();
	prefs.useLeftRightMouseProfile = getButton( MSG_LEFT_CLICK )->isPressed();
	//prefs.tutorials = getButton( MSG_TUTORIALS )->isPressed();

	//Do NOT setup a camera in mission.
	// A.  We don't need it cause the option is greyed out.
	// B.  It creates a mech which will NOT be deleted until we
	// come back to logistics, at which point, THESE heaps will be gone!!
	// Then, CRASH!
	if ( mission && strlen( mission->getMissionFileName() ) )
	{
	}
	else
	{
		camera.setMech( nullptr );
	}

}
void OptionsGamePlay::reset(const CPrefs& newPrefs)
{
	aiChoice = newPrefs.gameRules.ai;
	setDefsElementText("game.mcl_optionsgameplay.button.ai", aiButtonText(aiChoice));
	setDefsElementVisible("game.mcl_optionsgameplay.button.ai", !MPlayer && !mc2::net::active());
	for ( int i  = MSG_GREEN; i < MSG_ELITE + 1; i++ )
	{
		getButton( i )->press( 0 );
	}

	const long difficulty = std::clamp( newPrefs.GameDifficulty, 0L, 3L );
	getButton( MSG_GREEN + difficulty )->press( true );

	rects[36].setColor( newPrefs.baseColor );
	rects[37].setColor( newPrefs.highlightColor );
	applyColorPreview();
	colorPanelOpen = false;
	colorHexEditing = false;

	getButton( MSG_UNLIMITED_AMMO )->press( newPrefs.useUnlimitedAmmo );
	getButton( MSG_LEFT_CLICK )->press( newPrefs.useLeftRightMouseProfile );
//	getButton( MSG_TUTORIALS )->press( newPrefs.tutorials );
}

//*************************************************************************************************

//////////////////////////////////////////////

void OptionsHotKeys::init(long xOffset, long yOffset)
{


	hotKeyList.init( rects[0].x(), rects[0].y(), rects[0].width(), rects[0].height() );	
	helpTextArrayID = 2;
	HotKeyListItem::init();
	hotKeyList.setOrange(true);
	bShowDlg = 0;

	move( xOffset, yOffset );
	hotKeyList.move( xOffset, yOffset );
	helpTextArrayID = 2;
}

int		OptionsHotKeys::handleMessage( unsigned long message, unsigned long fromWho )
{
	switch( fromWho )
	{
		case MSG_RESET:
			reset(true);
			refreshHotKeyList();
			setDefsListSelection("game.mcl_optionshotkeys.list.hotkeys", -1);
			break;
	}

	return 1;
}

void OptionsHotKeys::refreshHotKeyList()
{
	if (!hasDefsUiPage())
		return;
	static const std::string kListKey = "game.mcl_optionshotkeys.list.hotkeys";
	MissionInterfaceManager::Command* commands = MissionInterfaceManager::getCommands();
	std::vector<std::string> rows;
	rows.reserve(hotKeyList.GetItemCount());
	for (int i = 0; i < hotKeyList.GetItemCount(); ++i) {
		HotKeyListItem* item = static_cast<HotKeyListItem*>(hotKeyList.GetItem(i));
		if (!item) continue;
		char descText[128] = {};
		cLoadString(commands[item->getCommand()].hotKeyDescriptionText, descText, 127);
		char keysString[256] = {};
		makeKeyString(item->getHotKey(), keysString);
		std::string row = descText;
		row += '\t';
		row += keysString;
		rows.push_back(std::move(row));
	}
	setDefsListKeyboard(kListKey, false, true);   // a changed key keeps the list where it was, so the new key shows in its row
	setDefsListItems(kListKey, rows);
	setDefsListItemColors(kListKey, {});   // small screens: the list draws the bright orange itself (UiDefs_draw.cpp)
}

void OptionsHotKeys::render()
{
	static PageLayoutCache cache;
	const SmallPage p = smallPageOf(*this, "game.mcl_optionshotkeys.button.reset_button");
	if (layoutCacheNeeds(*this, cache, p))
	{
		if (!p.isSmall) restoreDefsElementRects();
		else for (const char* k : { "command_header", "hotkey_header" })
			relayout(*this, std::string("game.mcl_optionshotkeys.text.") + k, false, [&](rl::IRect r) { r.y = 1; r.h = p.unitH - 1; return r; });
		rememberLayout(*this, cache, p, kHotKeysStampKeys);
	}
	if (!hasDefsUiPage())
		hotKeyList.render();
	LogisticsScreen::render();
}

// Dispatch ignores the old extended-key bit. Keep it in saved bindings.
static bool sameHotKey( long a, long b )
{
	return (a & ~0x100L) == (b & ~0x100L);
}

// A hidden shortcut for the same action would fire it twice in one frame.
static bool hiddenAliasDuplicates( long command, long key )
{
	const auto* commands = MissionInterfaceManager::getCommands();
	if ( command < 0 || command >= MAX_COMMAND )
		return false;
	for ( int c = 0; c < MAX_COMMAND; ++c )
		if ( c != command && commands[c].hotKeyDescriptionText == -1 && sameHotKey( commands[c].key, key ) && commands[c].function == commands[command].function )
			return true;
	return false;
}

// Where the swap handler sends the partner: its default key when no row holds it, else the key the edited row gives up.
static long swapPartnerDestinationOf( long partnerDefault, long editedKey, const std::vector<long>& rowKeys )
{
	if ( std::none_of( rowKeys.begin(), rowKeys.end(), [=](long k) { return sameHotKey( k, partnerDefault ); } ) )
		return partnerDefault;
	return editedKey;
}

void OptionsHotKeys::followWasdLayout()
{
	layoutShown = mc2::options::current().wasdLayout;
	draft.layout( layoutShown );	// the dispatch rule on the draft's own history: it moves only what it moved itself, never a key the player chose
	showDraft();
}

void OptionsHotKeys::update()
{
	static const std::string kListKey = "game.mcl_optionshotkeys.list.hotkeys";
	if ( layoutShown != mc2::options::current().wasdLayout )
		followWasdLayout();

	if ( bShowDlg )
	{
		LogisticsOKDialog* dlg = LogisticsOKDialog::instance();
		HK_TRACE("event=dlg_tick dlg=%p", static_cast<void*>(dlg));
		dlg->update(false);
		if ( dlg->isDone() )
		{
			int status = dlg->getStatus();
			HK_TRACE("event=dlg_done status=%d curHotKey=0x%08lx items=%ld sel=%ld",
				status, static_cast<unsigned long>(curHotKey),
				static_cast<long>(hotKeyList.GetItemCount()), static_cast<long>(hotKeyList.GetSelectedItem()));
			bShowDlg = 0;
			if ( LogisticsDialog::YES == status )
			{
				HK_TRACE("event=swap_begin");
				char keysString[256];
				keysString[0] = 0;

				makeKeyString( curHotKey, keysString );


				// With the defs page only the defs list holds the selection (the legacy list is always SelectItem(-1)).
				long index = hasDefsUiPage() ? getDefsListSelection(kListKey) : hotKeyList.GetSelectedItem();
				long oldKey = -1;

				if ( index > -1 )
				{
					HotKeyListItem* pItemToSet = static_cast<HotKeyListItem*>(hotKeyList.GetItem( index ));
					HK_TRACE("event=swap_target index=%ld pItemToSet=%p", index, static_cast<void*>(pItemToSet));
					// now I've got to find the other one with th new key and set it to the old key
					for ( int i = 0; i < hotKeyList.GetItemCount(); i++ )
					{
						HotKeyListItem* pTmpItem = static_cast<HotKeyListItem*>(hotKeyList.GetItem( i ));
						HK_TRACE("event=swap_iter i=%d pTmpItem=%p hotKey=0x%08lx cmd=%ld",
							i, static_cast<void*>(pTmpItem),
							pTmpItem ? static_cast<unsigned long>(pTmpItem->getHotKey()) : 0UL,
							pTmpItem ? static_cast<long>(pTmpItem->getCommand()) : -1L);
						if ( sameHotKey( pTmpItem->getHotKey(), curHotKey )  && pTmpItem != pItemToSet )
						{

							// first we've got to see if we can set to the default
							long*	defaultKeys = MissionInterfaceManager::getOldKeys();
							int defaultKey = defaultKeys[pTmpItem->getCommand()];
							HK_TRACE("event=swap_conflict_match i=%d defaultKey=0x%08x defaultKeys=%p",
								i, static_cast<unsigned>(defaultKey), static_cast<void*>(defaultKeys));
							for ( int j = 0; j < hotKeyList.GetItemCount(); j++ )
							{
								HotKeyListItem* pCheckItem = static_cast<HotKeyListItem*>(hotKeyList.GetItem( j ));
								if ( sameHotKey( pCheckItem->getHotKey(), defaultKey ) )
								{
									defaultKey = -1;
									break;
								}
							}

							if ( defaultKey != -1 )
								oldKey = defaultKey;
							else if ( pItemToSet )
								oldKey = pItemToSet->getHotKey();

							char tmpKeyStr[256];
							tmpKeyStr[0] = 0;
							HK_TRACE("event=swap_assign oldKey=0x%08lx tgt=%p", static_cast<unsigned long>(oldKey), static_cast<void*>(pTmpItem));
							makeKeyString( oldKey, tmpKeyStr );
							pTmpItem->setHotKey( oldKey );
							draft.edit( pTmpItem->getCommand(), oldKey );
							pTmpItem->setKey( tmpKeyStr );
						}
					}
					HK_TRACE("event=swap_finalize pItemToSet=%p curHotKey=0x%08lx", static_cast<void*>(pItemToSet), static_cast<unsigned long>(curHotKey));
					pItemToSet->setKey( keysString );
					pItemToSet->setHotKey( curHotKey ); draft.edit( pItemToSet->getCommand(), curHotKey );
					hotKeyList.SelectItem( -1 );
					setDefsListSelection(kListKey, -1);
					refreshHotKeyList();
				}
				HK_TRACE("event=swap_end");



			}
		}

		return;
	}
	LogisticsScreen::update();

	if (!hasDefsUiPage())
		hotKeyList.update();

	long tmpKey = 1;

	while( tmpKey ) // empty out keyboard buffers...
	{
		int index = hasDefsUiPage()
			? getDefsListSelection(kListKey)
			: hotKeyList.GetSelectedItem();
		tmpKey = 0;

		if ( index > -1 )
		{
			HotKeyListItem* pItem = static_cast<HotKeyListItem*>(hotKeyList.GetItem( index ));
			tmpKey = gos_GetKey();

			// Tab moves the keyboard focus off the list: it is navigation, not a binding, and the pending selection goes with the focus.
			if ( tmpKey && ((tmpKey >> 8) & 0x01ff) == KEY_TAB )
			{
				const bool shiftTab = gos_GetKeyStatus( KEY_LSHIFT ) != KEY_FREE || gos_GetKeyStatus( KEY_RSHIFT ) != KEY_FREE;
				if ( mc2::menufocus::leavesList( shiftTab ? mc2::menufocus::Key::Prev : mc2::menufocus::Key::Next ) )
				{
					hotKeyList.SelectItem( -1 );
					setDefsListSelection(kListKey, -1);
					break;
				}
			}

			if ( tmpKey )
			{
				char hotKeyString[256];
				hotKeyString[0] = 0;

				if ( 0 != makeInputKeyString( tmpKey, hotKeyString ) )
					return;

				// A chord that a hidden shortcut already uses for this action (or, in a swap, for the partner's action) is refused before any question.
				{
					bool duplicate = hiddenAliasDuplicates( pItem->getCommand(), tmpKey );
					std::vector<long> rowKeys;
					for ( int i = 0; i < hotKeyList.GetItemCount(); ++i )
						rowKeys.push_back( static_cast<HotKeyListItem*>(hotKeyList.GetItem( i ))->getHotKey() );
					for ( int i = 0; i < hotKeyList.GetItemCount() && !duplicate; ++i )
					{
						HotKeyListItem* pOther = static_cast<HotKeyListItem*>(hotKeyList.GetItem( i ));
						if ( sameHotKey( pOther->getHotKey(), tmpKey ) && pOther != pItem )
							duplicate = hiddenAliasDuplicates( pOther->getCommand(), swapPartnerDestinationOf( MissionInterfaceManager::getOldKeys()[pOther->getCommand()], pItem->getHotKey(), rowKeys ) );
					}
					if ( duplicate )
						break;
				}

				curHotKey = tmpKey;
				HK_TRACE("event=poll_input curHotKey=0x%08lx pItem=%p index=%d",
					static_cast<unsigned long>(curHotKey), static_cast<void*>(pItem), index);
				// check and see if anyone else is using this one...
				for ( int i = 0; i < hotKeyList.GetItemCount(); i++ )
				{
					HotKeyListItem* pTmpItem = static_cast<HotKeyListItem*>(hotKeyList.GetItem( i ));
					if ( sameHotKey( pTmpItem->getHotKey(), curHotKey )  && pTmpItem != pItem )
					{
						HK_TRACE("event=conflict_found i=%d pTmpItem=%p hotKey=0x%08lx bShowDlg_was=%d",
							i, static_cast<void*>(pTmpItem), static_cast<unsigned long>(pTmpItem->getHotKey()), bShowDlg ? 1 : 0);
						char otherDesc[128] = {};
						cLoadString( MissionInterfaceManager::getCommands()[pTmpItem->getCommand()].hotKeyDescriptionText, otherDesc, 127 );
						char message[256];
						std::snprintf( message, sizeof( message ), "This key is used by %s. Swap the two keys?", otherDesc );
						LogisticsOKDialog::instance()->setText( IDS_OPTIONS_HOTKEY_ERROR, IDS_DIALOG_NO, IDS_DIALOG_YES  );
						LogisticsOKDialog::instance()->setText( message );
						LogisticsOKDialog::instance()->begin();
						bShowDlg = true;
						break;
					}

				}

				// Bare digits select a unit group (missiongui_style.cpp), so they are taken even with no command row on the key.
				const long bareKey = curHotKey & 0x000ffff;
				if ( !bShowDlg && curHotKey == bareKey && bareKey >= KEY_0 && bareKey <= KEY_9 )
				{
					char message[256];
					std::snprintf( message, sizeof( message ), "This digit already selects a unit group. Bind it anyway?" );
					LogisticsOKDialog::instance()->setText( IDS_OPTIONS_HOTKEY_ERROR, IDS_DIALOG_NO, IDS_DIALOG_YES );
					LogisticsOKDialog::instance()->setText( message );
					LogisticsOKDialog::instance()->begin();
					bShowDlg = true;
				}

				// A pan letter (WASD camera keys on) or a key of a command with no row here is taken too, and the page cannot show whose.
				if ( !bShowDlg )
				{
					const auto* cmds = MissionInterfaceManager::getCommands();
					std::array<long, MAX_COMMAND> live{};
					std::array<bool, MAX_COMMAND> hasRow{};
					for ( int c = 0; c < MAX_COMMAND; ++c )
					{
						live[c] = cmds[c].key;
						hasRow[c] = cmds[c].hotKeyDescriptionText != -1;
					}
					if ( mc2::wasdkeys::reserved( live, hasRow, mc2::options::current().wasdLayout, curHotKey ) )
					{
						LogisticsOKDialog::instance()->setText( IDS_OPTIONS_HOTKEY_ERROR, IDS_DIALOG_NO, IDS_DIALOG_YES );
						LogisticsOKDialog::instance()->setText( "This key already moves the camera or runs another order. Bind it anyway?" );
						LogisticsOKDialog::instance()->begin();
						bShowDlg = true;
					}
				}

				if ( !bShowDlg )
				{
					pItem->setHotKey( tmpKey ); draft.edit( pItem->getCommand(), tmpKey );
					pItem->setKey( hotKeyString );
					hotKeyList.SelectItem( -1 );
					setDefsListSelection(kListKey, -1);
					refreshHotKeyList();
				}
				else
				{
					// gos_GetKey() does not consume from the SDL keyboard
					// state — it just reads first_pressed_ and returns. The
					// drain loop here would otherwise re-fetch the same key,
					// re-detect the same conflict, and re-call dialog begin()
					// every iteration, hanging the frame. Bail out when the
					// dialog has been raised; we'll resume after dismissal.
					tmpKey = 0;
					break;
				}
			}

		}
	}
}

void OptionsHotKeys::makeKeyString( long newKey, char* keysString )
{
	char shift[32];
	char control[32];
	char alt[32];

	cLoadString( IDS_SHIFT, shift, 31 );
	cLoadString( IDS_CONTROL, control, 31 );
	cLoadString( IDS_ALT, alt, 31 );

	long key = newKey;
	const auto lowKeyBits = key & 1048575u;
	const char* pKey = gos_DescribeKey(lowKeyBits << 8);

	if ( ((key & SHIFT)) )
	{
		strcat( keysString, shift );
		strcat( keysString, " + " );
	}

	if ( ((key & CTRL)) )
	{
		strcat( keysString, control );
		strcat( keysString, " + " );
	}
		
	if ( ((key & ALT)) )
	{
		strcat( keysString, alt );
		strcat( keysString, " + " );
	}	
	
	strcat( keysString, pKey );

}


int OptionsHotKeys::makeInputKeyString( long& tmpKey, char* hotKeyString )
{
		const char* pText = gos_DescribeKey( tmpKey & 0x0001ff00 );

		long tmp = ( tmpKey >> 8 ) & 0x01ff;
		// 0 is a key the game has no name for; Alt arrives as KEY_LALT/KEY_RALT, not KEY_LMENU.
		if ( tmp == 0 || tmp == KEY_LSHIFT || tmp == KEY_LMENU || tmp == KEY_LCONTROL
			|| tmp == KEY_LALT || tmp == KEY_RALT || tmp == KEY_LWIN || tmp == KEY_RWIN )
			return -1;

		long hotKey = tmp;

		bool shiftDn = userInput->shift();
		if ( shiftDn )
		{
			char shift[32];
			cLoadString( IDS_SHIFT, shift, 31 );

			hotKey |= SHIFT;
			strcat( hotKeyString, shift );
			strcat( hotKeyString, " + " );
		}
		bool ctrlDn = userInput->ctrl();
		if ( ctrlDn )
		{
			char control[32];
			cLoadString( IDS_CONTROL, control, 31 );

			hotKey |= CTRL;
			strcat( hotKeyString, control );
			strcat( hotKeyString, " + " );
		}
		bool altDn = userInput->alt();

		if ( altDn )
		{
			char alt[32];
			cLoadString( IDS_ALT, alt, 31 );

			hotKey |= ALT;
			strcat( hotKeyString, alt );
			strcat( hotKeyString, " + " );
		}

		strcat( hotKeyString, pText );
		tmpKey = hotKey;

		return 0;
}

void OptionsHotKeys::begin()
{
	HK_TRACE("event=screen_begin items=%ld", static_cast<long>(hotKeyList.GetItemCount()));
	helpTextArrayID = 2;
	reset(0);
	refreshHotKeyList();
}
void OptionsHotKeys::end()
{
	HK_TRACE("event=screen_end_begin items=%ld bShowDlg=%d", static_cast<long>(hotKeyList.GetItemCount()), bShowDlg ? 1 : 0);
	if ( draft.n == MAX_COMMAND )	// a WASD change made on the Controls page since this page was last shown
		followWasdLayout();
	for ( int i= 0; i < hotKeyList.GetItemCount(); i++ )
	{
		HotKeyListItem* pItem = static_cast<HotKeyListItem*>(hotKeyList.GetItem( i ));
		if ( pItem )
		{
			int Command = pItem->getCommand();
			int Key = pItem->getHotKey();
			HK_TRACE("event=screen_end_setkey i=%d cmd=%d key=0x%08x", i, Command, static_cast<unsigned>(Key));

			MissionInterfaceManager::setHotKey( Command, (gosEnum_KeyIndex)(Key & 0x000ffff),
				Key & SHIFT,Key & CTRL, Key & ALT );
		}
	}

	// The draft's history goes to the live table with its keys: the next sync and the file see the same moves. Commands with no row too.
	if ( draft.n == MAX_COMMAND )
	{
		const auto* cmds = MissionInterfaceManager::getCommands();
		for ( int c = 0; c < MAX_COMMAND; c++ )
		{
			if ( cmds[c].hotKeyDescriptionText == -1 && cmds[c].key != draft.keys[c] )
			{
				const long key = draft.keys[c];
				MissionInterfaceManager::setHotKey( c, (gosEnum_KeyIndex)(key & 0x000ffff), key & SHIFT, key & CTRL, key & ALT );
			}
			MissionInterfaceManager::getWasdMoved()[c] = draft.moved[c];
		}
	}

	bShowDlg= 0;

	hotKeyList.removeAllItems( true );
	HK_TRACE("event=screen_end_done");
//	MissionInterfaceManager::setHotKey(
}
void OptionsHotKeys::restoreDraftKeys( const mc2::wasdkeys::Draft& edited )
{
	draft = edited;
	showDraft();
}

// The rows show the draft's keys.
void OptionsHotKeys::showDraft()
{
	for ( int i = 0; i < hotKeyList.GetItemCount(); i++ )
	{
		auto* item = static_cast<HotKeyListItem*>(hotKeyList.GetItem( i ));
		const long key = item ? draft.keys[item->getCommand()] : 0;
		if ( !item || key == item->getHotKey() )
			continue;
		char keysString[128];
		keysString[0] = 0;
		makeKeyString( key, keysString );
		item->setHotKey( key );
		item->setKey( keysString );
	}
	refreshHotKeyList();
}

void OptionsHotKeys::reset( bool useOld )
{
	layoutShown = mc2::options::current().wasdLayout;
	MissionInterfaceManager::Command* commands = MissionInterfaceManager::getCommands();
	long*	oldKeys = MissionInterfaceManager::getOldKeys();
	if ( useOld )
		draft.defaults( std::span<const long>( oldKeys, MAX_COMMAND ), layoutShown );	// the stock table, laid out for the option as it is now
	else
	{
		MissionInterfaceManager::syncWasdLayout();	// the list shows the keys the mission dispatches, also before the first mission
		std::array<long, MAX_COMMAND> live{};
		for ( int i = 0; i < MAX_COMMAND; i++ )
			live[i] = commands[i].key;
		draft.start( live, std::span<const bool>( MissionInterfaceManager::getWasdMoved(), MAX_COMMAND ) );
	}

	hotKeyList.removeAllItems( true );
	char shift[32];
	char control[32];
	char alt[32];
	char descText[128];
	char keysString[128];

	cLoadString( IDS_SHIFT, shift, 31 );
	cLoadString( IDS_CONTROL, control, 31 );
	cLoadString( IDS_ALT, alt, 31 );

	for ( int i = 0; i < MAX_COMMAND; i++ )
	{
		if ( commands[i].hotKeyDescriptionText != -1 )
		{
			keysString[0] = 0;
			cLoadString( commands[i].hotKeyDescriptionText, descText, 127 );
			long key = draft.keys[i];
			makeKeyString( key, keysString );

			auto item = std::make_unique<HotKeyListItem>();
			item->setDescription( descText );
			item->setKey( keysString );		
			item->setHotKey( key );
			item->setCommand( i );
			hotKeyList.AddItem( item.release() );
			


		}
	}
}

//*************************************************************************************************

ScrollX::ScrollX()
{
	scrollMax = 0;
	scrollPos = 0;
	lastX = 0;
	scrollInc = 1;
	pageInc = 5;
}

long ScrollX::init(aButton* pLeft, aButton* pRight, aButton* pTab)
{

	aObject::init( pLeft->globalX(), pLeft->top(), 
		pRight->globalRight() - pLeft->globalX(), 
		pRight->bottom() - pRight->top() );

	buttons[0] = pLeft;
	buttons[1] = pRight;
	buttons[2] = pTab;

	pLeft->setPressFX( -1 );
	pLeft->setHighlightFX( -1 );
	pLeft->setDisabledFX( -1 );

	for (auto & button : buttons)
		button->setHoldTime( .01f );

	pLeft->moveTo( 0, 0 );
	pRight->moveTo( width() - pRight->width(), 0 );
	pTab->moveTo( pLeft->width() + 1, -1 );

	addChild( pLeft );
	addChild( pRight );
	addChild( pTab );

	setColor( 0 );


	return (NO_ERR);
}



void ScrollX::SetScrollMax(float newMax)
{
	scrollMax = newMax;
	buttons[2]->showGUIWindow(newMax != 0);
	ResizeAreas();
}	

void ScrollX::SetScrollPos(float newPos)
{
	newPos = std::max(newPos, 0.0f);
	newPos = std::min(newPos, scrollMax);
	scrollPos = newPos;
	ResizeAreas();	
	
}

void ScrollX::SetScroll( long newScrollPos )
{
	newScrollPos = std::max(newScrollPos, 0L);

	newScrollPos = static_cast<long>(std::min(static_cast<float>(newScrollPos), scrollMax));

	if ( getParent() )
		getParent()->handleMessage( aMSG_SCROLLTO, newScrollPos );
	
	SetScrollPos( newScrollPos );

}
void ScrollX::update()
{
	long mouseX = userInput->getMouseX();
	long mouseY = userInput->getMouseY();

		if ( userInput->isLeftDrag() && lastX ) // dragging the little tab
		{
			float delta = static_cast<float>(mouseX) - (buttons[0]->globalX() + buttons[0]->width() );
			// figure out what this translates to
			float physicalRange = width() - buttons[0]->width() - buttons[1]->width() - buttons[2]->width();
			float RealRange = scrollMax;
			if ( !physicalRange )
				physicalRange = RealRange;
			float newScrollPos = .5 + (delta)*RealRange/physicalRange;
			newScrollPos = std::max(newScrollPos, 0.0f);
			newScrollPos = std::min(newScrollPos, scrollMax);
			getParent()->handleMessage( aMSG_SCROLLTO, newScrollPos );


			SetScrollPos( newScrollPos );

		}
		else if ( pointInside( mouseX, mouseY ) )
		{
	
			if ( userInput->isLeftClick() || gos_GetKeyStatus(KEY_LMOUSE) == KEY_HELD )
			{
				lastX = 0;
				if ( buttons[2]->pointInside( mouseX, mouseY ) && 
					buttons[2]->pointInside( userInput->getMouseDragX(), userInput->getMouseDragY() ) )
					lastX = mouseX;
				else if ( getParent() )
				{
					buttons[2]->press( 0 );
					if ( !buttons[0]->pointInside( mouseX, mouseY )
						&& !buttons[1]->pointInside( mouseX, mouseY )
						&& pointInside(userInput->getMouseDragX(), userInput->getMouseDragY()) )
					{
						float physicalRange = width() - buttons[0]->width() - buttons[1]->width() - buttons[2]->width();
						float RealRange = scrollMax;
						float delta = static_cast<float>(mouseX) - (buttons[0]->globalX() + buttons[0]->width());
				
						// if above the thumb, page up, otherwise page down
						if ( mouseY < buttons[2]->top() )
						{
							float newScrollPos = (delta)*RealRange/physicalRange;
							if ( scrollPos - newScrollPos > pageInc )
							{
								newScrollPos = scrollPos - pageInc;
							}
							getParent()->handleMessage( aMSG_SCROLLTO, newScrollPos );
							SetScrollPos( newScrollPos );
						}
						else
						{
							float newScrollPos = (delta)*RealRange/physicalRange;
							if (  newScrollPos - scrollPos > pageInc )
							{
								newScrollPos = scrollPos + pageInc;
							}
							getParent()->handleMessage( aMSG_SCROLLTO, newScrollPos );
							SetScrollPos( newScrollPos );
						}
					}
					
				}
			}
			else
				buttons[2]->press( 0 );

		}
		else 
			buttons[2]->press( 0 );

		if ( userInput->leftMouseReleased() )
			lastX = 0;
		
	
	aObject::update();
}

int ScrollX::handleMessage( unsigned long message, unsigned long who )
{
	switch (who )
	{
		case aMSG_SCROLLUP:
			SetScrollPos( scrollPos - scrollInc );
			break;

		case aMSG_SCROLLDOWN:
			SetScrollPos( scrollPos + scrollInc );
			break;
	}

	return getParent()->handleMessage( who, who );
}

void ScrollX::ResizeAreas(void)
{
	float range, position;

	if (scrollMax == 0)
		return;

	range = width() - buttons[0]->width() - buttons[1]->width() - buttons[2]->width() - 4.f;	// one scrollwidth for buttons, one for tab. 2 for lines at either end.
	position = range * scrollPos / scrollMax;	//	center of scroll tab;

	buttons[2]->moveTo( globalX() + position + buttons[0]->width() + 2, globalY() + 1);

}

void ScrollX::Enable( bool enable )
{
	buttons[2]->disable( !enable );
	buttons[0]->disable( !enable );
	buttons[1]->disable( !enable );
}


void HotKeyListItem::init()
{
	if ( s_item )
		return;

	s_item = new HotKeyListItem();
	FitIniFile file;
	FullPathFileName path;
	path.init( artPath, "mcl_options_combobox1", ".fit" );
	if ( NO_ERR != file.open( path ) )
	{
		char error[256];
		mc2::fmt::to_buf( error, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)) );
		Assert( 0, 0, error );
		return;	
	}

	s_item->description.init( &file, "Text0" );
	s_item->text.init( &file, "Text1" );

	s_item->animations[0].init( &file, "Animation0" );
	s_item->animations[1].init( &file, "Animation1" );
	s_item->animations[2].init( &file, "Animation2" );

	s_item->rects[0].init( &file, "Rect0" );
	s_item->rects[1].init( &file, "Rect1" );
}
void HotKeyListItem::render()
{


	aAnimGroup::STATE curState = (aAnimGroup::STATE)getState();

	for (auto & animation : animations)
	{
		animation.setState( curState );
		animation.update();
	}
	text.setColor( animations[1].getCurrentColor( curState ) );
	description.setColor( animations[0].getCurrentColor( curState ) );
	rects[1].setColor( animations[2].getCurrentColor( curState ) );
	aObject::render();
}

void HotKeyListItem::update()
{

}

void HotKeyListItem::setDescription( mc2::czstring pText )
{
	description.setText( pText );
}
void HotKeyListItem::setKey( mc2::czstring pText )
{
	text.setText( pText );
}
HotKeyListItem::~HotKeyListItem() 
{
	removeAllChildren( 0 );
}
HotKeyListItem::HotKeyListItem( )
{
	if ( s_item )
	{
		description = s_item->description;
		text = s_item->text;
		for ( int i = 0; i < 3; i++ )
			animations[i] = s_item->animations[i];

		rects[0] = s_item->rects[0];
		rects[1] = s_item->rects[1];
		aObject::init( 0, 0, rects[1].right(), rects[0].bottom()+1 );

		addChild( &rects[1] );
		addChild( &description );
		addChild( &text );
		addChild( &rects[0] );


	}
}


