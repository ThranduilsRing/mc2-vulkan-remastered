#include "career_dialog.h"
#include "career_pages.h"
#include "imgui.h"
#include "mainmenu.h"
#include "mclib.h"
#include "abutton.h"
#include "inifile.h"
#include "prefs.h"
#include "gamesound.h"
#include "sounds.h"
#include "utils/mc2log.h"
#include "../GuiRuntime/GuiRuntime.h"
#include <string>

extern CPrefs prefs;

std::unique_ptr<CareerDialog> CareerDialog::s_instance = nullptr;

namespace {
constexpr long kMountX = 169, kMountY = 200;   // as the Game Rules dialog's rules column
constexpr unsigned long kPrimary = 90, kCancel = 91, kOrder = 92, kBack = 93;
constexpr int kLines = 8;
std::string lineKey( int i ) { return "game.mcl_career.text.line" + std::to_string( i ); }
}  // namespace

CareerDialog::CareerDialog() = default;
CareerDialog::~CareerDialog() = default;

bool CareerDialog::init()
{
	if ( s_instance ) return true;
	auto d = std::make_unique<CareerDialog>();
	FullPathFileName backgroundPath;
	backgroundPath.init(artPath, "mcl_sp", ".fit");
	FitIniFile backgroundFile;
	if (backgroundFile.open(backgroundPath) != NO_ERR) return false;
	d->menuBackground.init(backgroundFile, "Static", "Text", "Rect", "Button", nullptr, "AnimObject");
	if ( !d->tryInitDefsOnly( "mcl_career.fit" ) )
	{
		MC2_LOG( Ui, Warn, "career dialog: mcl_career defs page not available; the career preview is skipped" );
		return false;
	}
	if ( !d->useSoloMissionFrame( kMountX, kMountY, false ) ) return false;
	s_instance = std::move( d );
	return true;
}

void CareerDialog::begin()
{
	moveTo( kMountX, kMountY );
	status = RUNNING;
	bDone = false;
	confirmLeave = false;
	mc2::career::previewOpen = true;
	mc2::career::openPage( mc2::career::homePage() );
	// This window opens on the title menu, where no mission runs: a contract still marked as deployed was left before its end (the player quit
	// the bay, or its map did not load). Only here: refresh() also runs right after a LAUNCH.
	if ( LogisticsData::instance && LogisticsData::instance->career.recall() )
		mc2::career::previewNotice() = "The mission was not played to its end: the contract is ready again.";
	refresh();
	soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
	gos_KeyboardFlush();
}

void CareerDialog::refresh()
{
	mc2::career::previewEnter();   // the depleted-roster recovery runs before the offers decide whether PICK is shown
	mc2::career::followCompany();
	const auto lines = mc2::career::page().lines();
	for ( int i = 0; i < kLines; ++i ) setDefsElementText( lineKey( i ), i < static_cast<int>( lines.size() ) ? lines[i].c_str() : "" );
	if ( confirmLeave ) setDefsElementText( lineKey( 0 ), "Save failed. RETRY saves the company. BACK leaves without saving." );
	const std::string primary = confirmLeave ? "RETRY" : mc2::career::page().primary();
	setDefsElementVisible( "game.mcl_career.button.accept", !primary.empty() );
	setDefsElementDisabled( "game.mcl_career.button.accept", primary.empty() );
	if ( !primary.empty() ) setDefsElementText( "game.mcl_career.button.accept", primary.c_str() );
	const std::string cancel = confirmLeave ? "" : mc2::career::page().cancel();
	setDefsElementVisible( "game.mcl_career.button.cancel", !cancel.empty() );
	setDefsElementDisabled( "game.mcl_career.button.cancel", cancel.empty() );
	if ( !cancel.empty() ) setDefsElementText( "game.mcl_career.button.cancel", cancel.c_str() );
	const std::string order = confirmLeave ? "" : mc2::career::page().order();
	setDefsElementVisible( "game.mcl_career.button.order", !order.empty() );
	setDefsElementDisabled( "game.mcl_career.button.order", order.empty() );
	if ( !order.empty() ) setDefsElementText( "game.mcl_career.button.order", order.c_str() );
}

int CareerDialog::handleMessage( unsigned long, unsigned long who )
{
	if ( bDone ) return 0;
	if ( who == kPrimary || who == YES ) {
		if ( confirmLeave ) {
			auto& data = *LogisticsData::instance;
			data.saveHubTransaction();
			confirmLeave = data.hubSaveFailed;
			if ( !confirmLeave ) mc2::career::previewNotice() = "Company saved.";
			refresh();
			return 0;
		}
		const auto action = mc2::career::page().pressPrimary();
		if ( action == mc2::career::Action::launch ) { launchRequested = true; status = YES; bDone = true; }
		if ( action == mc2::career::Action::start ) startRequested = true;
		if ( action == mc2::career::Action::trip ) tripRequested = true;
		refresh();
	}
	else if ( who == kCancel ) { mc2::career::page().pressCancel(); refresh(); }
	else if ( who == kOrder ) { mc2::career::page().pressOrder(); refresh(); }
	else if ( who == kBack || who == NO ) {
		auto* data = LogisticsData::instance;
		if ( !confirmLeave && data && data->career.active() && data->hubSaveFailed ) {
			confirmLeave = true;
			refresh();
		} else { status = NO; bDone = true; }
	}
	return 0;
}

void CareerDialog::update()
{
	if ( bDone ) return;
	const bool arrived = mc2::career::packMapsArrived();
	menuBackground.update();
	userInput->mouseOn();
	userInput->setMouseCursor( mState_NORMAL );
	LogisticsScreen::update();
	if ( arrived && !bDone ) refresh();
	if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED ) handleMessage( 0, kBack );
}

void CareerDialog::render()
{
	MainMenu::renderPlanetBackground(menuBackground);
	gos_SetHudScaleExempt( true );
	GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
	drawRect( rect, 0xaf000000 );
	LogisticsScreen::render( 0, 0 );
}

// The entry button sits one menu-button stride under EXIT, in the same canvas column.
bool CareerDialog::entryRect( LogisticsScreen& menu, float& x, float& y, float& w, float& h )
{
	float ex, ey, ew, eh, ox, oy, ow, oh, nx, ny, nw, nh;
	if ( !menu.getDefsElementScreenRect( "game.mcl_mm.button.exit", ex, ey, ew, eh ) ||
		!menu.getDefsElementScreenRect( "game.mcl_mm.button.options", ox, oy, ow, oh ) ||
		!menu.getDefsElementScreenRect( "game.mcl_mm.button.encyclopedia", nx, ny, nw, nh ) ) return false;
	x = ex; w = ew; h = eh; y = ey + ( ny - oy );
	return true;
}

void CareerDialog::drawEntry( LogisticsScreen& menu, HGOSFONT3D, mc2::czstring text )
{
	float x, y, w, h;
	if ( !entryRect( menu, x, y, w, h ) ) return;
	const auto mouse = ImGui::GetIO().MousePos;
	const bool over = mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + h;
	menu.drawDefsButtonArt( "game.mcl_mm.button.exit", x, y, w, h, text, static_cast<int>( h * 0.36f ), over && userInput->getMouseLeftButtonState() == MC2_MOUSE_DOWN );
}

bool CareerDialog::entryClicked( LogisticsScreen& menu )
{
	float x, y, w, h;
	const auto mouse = ImGui::GetIO().MousePos;
	return userInput->isLeftClick() && entryRect( menu, x, y, w, h ) && mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + h;
}
