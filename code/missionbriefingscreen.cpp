#define MISSIONBRIEFINGSCREEN_CPP
//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include <memory>
#include <algorithm>
#include "../mclib/texture_assets.h"
#include "../RenderCore/KtxLoader.h"
#include "../GameOS/gameos/texture_decode.h"
#include <filesystem>
#include <unordered_map>
#include "campaign_preview.h"
#include"missionbriefingscreen.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "gos_crashbundle.h"
#include"mechbayscreen.h"
#include"logisticsdata.h"
#include"inifile.h"
#include"packet.h"
#include "../res/strings.res.h"
#include"objective.h"
#include"tacmap.h"
#include"multplyr.h"
#include"chatwindow.h"
#include"gamesound.h"
#include "mc2fmt.h"
#include "imgui.h"
#include "campaign_shell.h"
#include "mission_init_caps.h"
#include "loading_detail.h"
#include "../mclib/vfs.h"


constexpr int MAP_INDEX = 32;
constexpr int BUTTON_TEXT = 34;
constexpr int VIDEO_SCREEN = 33;
constexpr int RP_INDEX = 1;
// Owner 12-01: "the model should be a bit bigger". Scales the objective preview model; the preview
// window is the free area of the VIDCOM box left of the buttons (see render()).
constexpr float kObjectiveModelBoost = 2.3f;


namespace {
constexpr unsigned long kActiveObjectiveColor = 0xffffb04a;
// Spaces as wide as the active goal's "> " mark in the list's face, so a goal without the mark lines up with the one that has it.
std::string objectiveMarkPad()
{
	constexpr int px = 16;
	if ( auto* font = static_cast<ImFont*>( GuiRuntime::FindUiFont( "agency", px ) ) )
	{
		const float mark = font->CalcTextSizeA( static_cast<float>( px ), FLT_MAX, 0.f, "> " ).x;
		const float space = font->CalcTextSizeA( static_cast<float>( px ), FLT_MAX, 0.f, " " ).x;
		if ( space > 0.f )
			return std::string( static_cast<std::size_t>( std::max( 1L, std::lround( mark / space ) ) ), ' ' );
	}
	return "  ";
}
// Legacy briefing strings embed font-control backslashes and use '/' as a hard line
// break; strip the '\' and turn '/' into newlines (mirrors mechlopedia's cleanLegacyDescription).
std::string cleanBriefingText( const char* text )
{
	std::string out;
	for ( const char* p = text; p && *p; ++p )
	{
		if ( *p == '\\' ) continue;
		out.push_back( *p == '/' ? '\n' : *p );
	}
	return out;
}

// Word-wrap `text` to ~maxChars/line, appending each wrapped line (with the item's
// colour) to the parallel lists the defs GuiList renders (its rows are fixed one-line
// height, so long items must be pre-wrapped). Existing '\n' breaks are preserved.
void appendWrapped( std::vector<std::string>& lines, std::vector<unsigned int>& colors,
	std::string_view text, unsigned int color, size_t maxChars )
{
	size_t start = 0;
	for ( ;; )
	{
		size_t nl = text.find( '\n', start );
		std::string seg(text.substr( start, nl == std::string::npos ? std::string::npos : nl - start ));
		if ( seg.empty() )
		{
			lines.push_back( std::string() );
			colors.push_back( color );
		}
		size_t p = 0;
		while ( p < seg.size() )
		{
			size_t take = seg.size() - p;
			if ( take > maxChars )
			{
				take = maxChars;
				size_t sp = seg.rfind( ' ', p + take );
				if ( sp != std::string::npos && sp > p )
					take = sp - p;
			}
			lines.push_back( seg.substr( p, take ) );
			colors.push_back( color );
			p += take;
			while ( p < seg.size() && seg[p] == ' ' ) ++p;
		}
		if ( nl == std::string::npos ) break;
		start = nl + 1;
	}
}
} // namespace


MissionBriefingScreen::MissionBriefingScreen(  )
{
	status = RUNNING;
	LogisticsScreen::helpTextArrayID = 4;

}

MissionBriefingScreen::~MissionBriefingScreen()
{

	missionListBox.destroy();  //NO Default destructor for aListBox.  Just call destroy.
}

//-------------------------------------------------------------------------------------------------


void MissionBriefingScreen::init( FitIniFile* file )
{
	setLayoutNeeds( { "mcl_mn.fit", 36, 6, 6, 0, 5, true } ); // stock element counts; see LayoutNeeds
	// MCO's 4-static briefing is the TAIL of stock's 36 (map 32, video 33, button text 34, 35);
	// staticsAtTail seats it there so the statics[32..35] indices below stay valid.
	LogisticsScreen::init( *file, "Static", "Text", "Rect", "Button" );
	defsHelpTextKey = "game.mcl_mn.text.help_text";
	for ( int i= 0; i < buttonCount; i++ )
		buttons[i].setMessageOnRelease();

	missionListBox.init( rects[1].left(), rects[1].top(),
						rects[1].width(), rects[1].height() );

	missionListBox.setPressFX( -1 );
	missionListBox.setHighlightFX( -1 );
	missionListBox.setDisabledFX( -1 );

	if (aButton* b = getButton( MN_MSG_PLAY )) b->showGUIWindow( 0 );
	else mc2::fmt::print_err("[MISSION_LAYOUT] file={} missing button ID={}\n", mc2::fmt::safe(file->getFilename()), MN_MSG_PLAY);
	if (aButton* b = getButton( MN_MSG_STOP )) b->showGUIWindow( 0 );
	else mc2::fmt::print_err("[MISSION_LAYOUT] file={} missing button ID={}\n", mc2::fmt::safe(file->getFilename()), MN_MSG_STOP);
	if (aButton* b = getButton( MN_MSG_PAUSE )) b->showGUIWindow( 0 );
	else mc2::fmt::print_err("[MISSION_LAYOUT] file={} missing button ID={}\n", mc2::fmt::safe(file->getFilename()), MN_MSG_PAUSE);
	if (!getButton(MB_MSG_PREV))
		mc2::fmt::print_err("[MISSION_LAYOUT] file={} missing button ID={}\n", mc2::fmt::safe(file->getFilename()), MB_MSG_PREV);
	camera.init( statics[VIDEO_SCREEN].left(), statics[VIDEO_SCREEN].top(),
		statics[VIDEO_SCREEN].right(), statics[VIDEO_SCREEN].bottom() );


}

void MissionBriefingScreen::render(int xOffset, int yOffset )
{
	// Match LogisticsScreen::render: while transitioning out (NEXT/BACK) isShowing()
	// goes false and the defs page stops; skip the camera + ImGui-layer markers too so
	// they don't linger on top of the loading screen until the next page loads.
	if ( !isShowing() )
		return;
	LogisticsScreen::render( xOffset, yOffset );

	// PREVIEW-FBO-FIXED-800x600-1: no defs/ImGui placement rect known for this
	// camera; composite via the same real-resolution ratio used elsewhere
	// (GuiRuntime::GetDisplaySize / Environment.screenWidth,Height), applied to
	// camera.bounds[] (unscaled legacy 800x600 rect from camera.init() above).
	if (camera.hasObject())
	{
		// Stock Rect4 is the preview window; the adjacent controls stay outside it.
		float sx = 1.f, sy = 1.f, cox = 0.f, coy = 0.f;
		aObject::getCanvasTransform( sx, sy, cox, coy );
		float px = camera.bounds[0] * sx + cox, py = camera.bounds[1] * sy + coy;
		float pw = (camera.bounds[2] - camera.bounds[0]) * sx;
		float ph = (camera.bounds[3] - camera.bounds[1]) * sy;
		getDefsElementScreenRect("game.mcl_mn.rect.thin_line_divider_between_obj_animation_and_play_stop_pause_buttons", px, py, pw, ph);
		// Owner 12-01: the VIDCOM box is the briefing-audio control box. While the model shows,
		// blank the WHOLE box (stock art and scanlines included); the model draws over it.
		// The play/pause/stop buttons sit inside the box (right column) and stay drawn.
		{
			float bx, by, bw, bh;
			if ( getDefsElementScreenRect( "game.mcl_mn.image.describes_area_that_obj_animation_must_fit_inside", bx, by, bw, bh ) )
			{
				static const char* kBtn[3] = { "game.mcl_mn.button.play_button",
					"game.mcl_mn.button.pause_button", "game.mcl_mn.button.stop_button" };
				float r[3][4];
				int n = 0;
				for ( const char* k : kBtn )
					if ( getDefsElementScreenRect( k, r[n][0], r[n][1], r[n][2], r[n][3] ) ) n++;
				if ( n == 0 )
					GuiRuntime::DrawUiRect( bx, by, bw, bh, 0xff000000, true );
				else
				{
					float cl = r[0][0], cr = r[0][0] + r[0][2];
					for ( int i = 1; i < n; i++ ) { cl = std::min( cl, r[i][0] ); cr = std::max( cr, r[i][0] + r[i][2] ); }
					GuiRuntime::DrawUiRect( bx, by, cl - bx, bh, 0xff000000, true );
					// The model is centred in the free area left of the buttons.
					px = bx; py = by; pw = cl - bx; ph = bh;
					camera.init( ( px - cox ) / sx, ( py - coy ) / sy, ( px + pw - cox ) / sx, ( py + ph - coy ) / sy );
					GuiRuntime::DrawUiRect( cr, by, bx + bw - cr, bh, 0xff000000, true );
					float y = by;
					for ( int pass = 0; pass <= n; pass++ )	// gaps in the button column
					{
						float top = by + bh; int pick = -1;
						for ( int i = 0; i < n; i++ ) if ( r[i][1] >= y && r[i][1] < top ) { top = r[i][1]; pick = i; }
						if ( top > y ) GuiRuntime::DrawUiRect( cl, y, cr - cl, top - y, 0xff000000, true );
						if ( pick < 0 ) break;
						y = r[pick][1] + r[pick][3];
					}
				}
			}
		}
		camera.setPreviewOffscreen( true );
		camera.fitPreviewToPanel();
		camera.render();
		const bool clipped = GuiRuntime::PushUiClipRect(px, py, pw, ph);
		camera.drawPreviewToPanel(px, py, pw, ph);
		if (clipped) GuiRuntime::PopUiClipRect();
	}

	// Re-sync objective rows each frame so the auto-cycling selection's mark and
	// colour show in the defs GuiList.
	if ( activeTab == 0 )
		syncObjectivesToDefs( true );
	if ( briefingTabs.any() && xOffset == 0 && yOffset == 0 )
		drawBriefingTabs();

	// Draw the objective markers on the defs minimap (ImGui layer, on top of the map
	// image), aligned to the scaled map rect. The legacy gos objectiveButtons are kept
	// only for the cycle/click state + colour; we render the markers here instead of
	// their (0,0-anchored, under-the-defs-map) gos draw.
	// Only overlay the markers when the screen is settled at its home position.
	// During a NEXT/BACK slide the base render scrolls its content by xOffset/yOffset,
	// but these markers are anchored to the defs map at fixed display coords (they can't
	// scroll with it), so drawing them mid-slide snaps them to their final spot and they
	// hang there -- bleeding onto the adjacent screen -- until the animation completes.
	if ( xOffset == 0 && yOffset == 0 )
	{
		float mx, my, mw, mh;
		if ( getDefsElementScreenRect( "game.mcl_mn.image.describes_area_that_mission_map_goes_into", mx, my, mw, mh ) )
		{
			// Marker size proportional to the map (~7% of its width) so it matches the
			// OG at any resolution; resize() only changes the quad extent (keeps the UV).
			const long ms = static_cast<long>(( mw * 0.07f ));
			for ( int i = 0; i < MAX_OBJECTIVES; i++ )
			{
				if ( !objectiveButtons[i] || objMarkerFx[i] < 0.f )
					continue;
				const float px = mx + objMarkerFx[i] * mw;
				const float py = my + objMarkerFy[i] * mh;
				// Position (display space, centred) = also the click hit-box.
				objectiveButtons[i]->moveTo( static_cast<long>(( px - ms / 2.f )), static_cast<long>(( py - ms / 2.f )) );
				objectiveButtons[i]->resize( ms, ms );
			}
			// Keep each objective inside its own button: separate a nearby pair when the new box fits the map and clears the others.
			for ( int i = 0; i < MAX_OBJECTIVES; ++i )
			{
				auto* b = objectiveButtons[i].get();
				if ( !b || objMarkerFx[i] < 0.f ) continue;
				const long x = b->globalX(), y = b->globalY();
				for ( int j = 0; j < i; ++j )
				{
					const auto* a = objectiveButtons[j].get();
					if ( !a || objMarkerFx[j] < 0.f ) continue;
					const long dx = x - a->globalX(), dy = y - a->globalY();
					const long gap = ms + 2 - std::max( std::abs( dx ), std::abs( dy ) );
					if ( gap <= 2 || gap >= ms / 2 ) continue;
					long nx = x, ny = y;
					if ( std::abs( dx ) >= std::abs( dy ) ) nx += dx < 0 ? -gap : gap;
					else ny += dy < 0 ? -gap : gap;
					if ( nx < mx || ny < my || nx + ms > mx + mw || ny + ms > my + mh ) continue;
					bool clear = MPlayer || dropZoneFx < 0.f ||
					             std::abs( nx + ms / 2.f - ( mx + dropZoneFx * mw ) ) > ms + 1 ||
					             std::abs( ny + ms / 2.f - ( my + dropZoneFy * mh ) ) > ms + 1;
					for ( int k = 0; k < MAX_OBJECTIVES; ++k )
						if ( const auto* c = objectiveButtons[k].get(); c && k != i && objMarkerFx[k] >= 0.f &&
						     std::abs( nx - c->globalX() ) <= ms && std::abs( ny - c->globalY() ) <= ms )
							clear = false;
					if ( clear ) { b->moveTo( nx, ny ); break; }
				}
			}
			if ( !MPlayer && dropZoneFx >= 0.f )
			{
				const float dpx = mx + dropZoneFx * mw;
				const float dpy = my + dropZoneFy * mh;
				dropZoneButton.moveTo( static_cast<long>(( dpx - ms / 2.f )), static_cast<long>(( dpy - ms / 2.f )) );
				dropZoneButton.resize( ms, ms );
			}
			// Draw all markers with their REAL gos art (the mcl_mn_4 per-objective /
			// drop-zone icons, tinted by the auto-cycle colour) routed into the ImGui HUD
			// layer on top of the defs map (1:1 bridge — positions are display-space).
			aObject::beginGuiBridge( 1.f, 1.f );
			for ( int i = 0; i < MAX_OBJECTIVES; i++ )
				if ( objectiveButtons[i] && objMarkerFx[i] >= 0.f )
					objectiveButtons[i]->render();
			if ( !MPlayer && dropZoneFx >= 0.f )
				dropZoneButton.render();
			aObject::endGuiBridge();
		}
	}

	// dropZoneButton is drawn with the objective markers (defs-map overlay) above.

	if ( MPlayer && ChatWindow::instance() )
		ChatWindow::instance()->render(xOffset, yOffset);





}

void MissionBriefingScreen::update()
{
	const bool tourRunning = !bClicked; // any click below halts the tour: this is its state before this frame's click

	// The career's home campaign has no mission selection to go back to: its one mission is the contract.
	if ( MPlayer || LogisticsData::instance->isSingleMission() || LogisticsData::instance->isHomeCampaign() )
	{
		if (aButton* b = getButton( MB_MSG_PREV )) b->disable( true );

	}
	else
		if (aButton* b = getButton( MB_MSG_PREV )) b->disable( false );

	int oldSel = missionListBox.GetSelectedItem();
	missionListBox.update();

	if ( userInput->isLeftClick() )
	{
		float csx = 1.f, csy = 1.f, cox = 0.f, coy = 0.f;
		aObject::getCanvasTransform( csx, csy, cox, coy );
		// The mouse is in the 800x600 logical canvas; the hit rects are screen pixels.
		const auto screenMouse = mc2::caps::canvasMouseToScreen( userInput->getMouseX(), userInput->getMouseY(), csx, csy, cox, coy );
		const float mx = screenMouse.x, my = screenMouse.y;
		for ( int t = 0; t < tabHitCount; t++ )
		{
			const TabHit& h = tabHits[t];
			if ( mx >= h.x && mx < h.x + h.w && my >= h.y && my < h.y + h.h && h.id != activeTab )
			{
				activeTab = h.id;
				applyBriefingTab();
				soundSystem->playDigitalSample( LOG_VIDEOBUTTONS );
			}
		}
	}

	if ( userInput->isLeftClick() )
	{
		float csx = 1.f, csy = 1.f, cox = 0.f, coy = 0.f;
		aObject::getCanvasTransform( csx, csy, cox, coy );
		// The objective buttons stand in screen pixels, like the tabs above: scale the mouse the same way.
		const auto screenMouse = mc2::caps::canvasMouseToScreen( userInput->getMouseX(), userInput->getMouseY(), csx, csy, cox, coy );
		bClicked = true;
		for ( int i = 0; i < MAX_OBJECTIVES; i++ )
		{
			if ( objectiveButtons[i] && objectiveButtons[i]->isShowing() && objMarkerFx[i] >= 0.f &&
				objectiveButtons[i]->pointInside( static_cast<long>( screenMouse.x ), static_cast<long>( screenMouse.y ) ) )
			{
				// find the item that has this objective
				for ( int j = 0; j < missionListBox.GetItemCount(); j++ )
				{
					if ( missionListBox.GetItem( j )->getID() == i )
					{
						missionListBox.SelectItem( j );
						break;
					}
				}
			}

		}
	}

	runTime += frameLength;

	long selItem = missionListBox.GetSelectedItem( );
	int ID = -1;

	if ( selItem != -1 )
		ID = missionListBox.GetItem( selItem )->getID();

	if ( selItem != -1 && oldSel != selItem )
	{
		bClicked = true;


		// set old selections back to white
		for ( int i= 0; i < missionListBox.GetItemCount(); i++ )
		{
			if ( missionListBox.GetItem( i )->getID() != -1 )
			{
				missionListBox.GetItem( i )->setColor( 0xffffffff );
				if ( objectiveButtons[missionListBox.GetItem( i )->getID()] )
					objectiveButtons[missionListBox.GetItem( i )->getID()]->setColor( 0xffffffff );
			}
		}

		if ( ID != -1  )
		{
			if ( !objectiveModels[ID].empty() )
			{
				camera.setObject( objectiveModels[ID].c_str(), modelTypes[ID], modelColors[ID][0],
					modelColors[ID][1], modelColors[ID][2] );

				camera.setScale( modelScales[ID] * kObjectiveModelBoost );
				soundSystem->playDigitalSample( LOG_VIDEOBUTTONS );
				statics[35].showGUIWindow( 0 );
			}
			else
			{
				camera.setObject( nullptr, -1 );

				statics[35].showGUIWindow( true );
			}

			missionListBox.GetItem( selItem )->setColor( kActiveObjectiveColor );

			if ( objectiveButtons[ID] )
				objectiveButtons[ID]->setColor( kActiveObjectiveColor );
		}


	}


	if ( !bClicked && runTime > 3.0 ) // every second switch selection until user clicks
	{
		runTime = 0;

		// turn old sel back into white
		if ( selItem != -1 && ID != -1 )
		{
			missionListBox.GetItem( selItem )->setColor( 0xffffffff );
			if ( objectiveButtons[ID] )
				objectiveButtons[ID]->setColor( 0xffffffff );
		}

		if ( restartTour )
			selItem = -1;
		selItem++;
		restartTour = false;

		const long rows = missionListBox.GetItemCount();
		long next = selItem;
		selItem = -1;
		for ( long left = rows; left > 0; --left )
		{
			if ( next >= rows )
				next = 0;
			if ( missionListBox.GetItem(next)->getID() != -1 )
			{
				selItem = next;
				break;
			}
			++next;
		}

		missionListBox.SelectItem( selItem );

		if ( mc2_diag::tagRequested( "BRIEFING" ) ) MC2_LOG(Ui, Info, "[BRIEFING] tour item={:d} objective={:d}", mc2::fmt::as_i32( selItem ),
			mc2::fmt::as_i32( selItem != -1 ? missionListBox.GetItem( selItem )->getID() : -1 ));


		if ( selItem != -1 )
		{
			int ID = missionListBox.GetItem(selItem)->getID();
			if ( ID != -1 )
			{
				missionListBox.GetItem( selItem )->setColor( kActiveObjectiveColor );
				if ( objectiveButtons[ID] )
					objectiveButtons[ID]->setColor( kActiveObjectiveColor );
				camera.setObject( objectiveModels[ID].c_str(), modelTypes[ID], modelColors[ID][0],
					modelColors[ID][1], modelColors[ID][2]);
				camera.setScale( modelScales[ID] * kObjectiveModelBoost );
				if ( !objectiveModels[ID].empty() )
					statics[35].showGUIWindow( 0 );
				else
					statics[35].showGUIWindow( 1 );
			}
			else
			{
				camera.setObject( nullptr, -1 );

				statics[35].showGUIWindow( 1 );
			}
		}
	}

	camera.update();

	if ( !MPlayer || !ChatWindow::instance()->pointInside(userInput->getMouseX(), userInput->getMouseY()) )
		LogisticsScreen::update();

	 if ( MPlayer && ChatWindow::instance() )
	 {
		 if ( ChatWindow::instance()->pointInside(userInput->getMouseX(), userInput->getMouseY()) )
			textObjects[helpTextArrayID].setText( "" );

		ChatWindow::instance()->update();
	 }

	// The vidcom buttons only leave a request (LogisticsScreen::update above): PLAY runs the tour again from the first
	// objective at once, STOP halts it, PAUSE halts a running tour and resumes a halted one.
	if ( tourRequest )
	{
		bClicked = tourRequest == MN_MSG_STOP || ( tourRequest == MN_MSG_PAUSE && tourRunning );
		restartTour = tourRequest == MN_MSG_PLAY;
		runTime = restartTour ? 3.0f : 0.0f;
		tourRequest = 0;
	}

}

static long pakThumbnail( std::string_view pakFile, std::string_view missionName );

// A preview texture from an image file (VFS or disk), upside down and opaque like the pak thumbnails. Authored previews must be square
// 128..2048; a generated one (a terrain colour map) may be any size and is box-sampled to 256, once per file.
// The pixels are kept, not the texture: every caller owns the texture it gets and frees it.
static long previewTextureFromImage( std::string_view imagePath, bool generated )
{
	static std::unordered_map<std::string, std::vector<DWORD>> generatedCache;
	const std::string path( imagePath );
	if ( generated )
	{
		static auto seen = mc2::vfs::generation();
		if ( const auto current = mc2::vfs::generation(); current != seen )
		{
			generatedCache.clear();
			seen = current;
		}
		if ( generatedCache.contains( path ) )
			return mc2::textures::fromPixels( generatedCache.at( path ).data(), gos_Texture_Solid, 0, 256 );
	}
	File imageFile;
	if ( imageFile.open( path.c_str() ) != NO_ERR || imageFile.getLength() <= 0 || imageFile.getLength() > 64 * 1024 * 1024 )
		return 0;
	std::vector<uint8_t> bytes( imageFile.getLength() );
	if ( imageFile.read( bytes.data(), static_cast<long>( bytes.size() ) ) != bytes.size() )
		return 0;
	auto image = mc2tex::decodeMemory( bytes.data(), bytes.size(), path.c_str(), gos_Texture_Solid, 0 );
	if ( !image || image->width < 1 || image->height < 1 )
		return 0;
	if ( !generated && ( image->width != image->height || image->width < 128 || image->width > 2048 ) )
		return 0;
	const int side = generated ? 256 : image->width;
	const int stride = image->layout == mc2tex::PixelLayout::RGB8 ? 3 : 4;
	std::vector<DWORD> pixels( static_cast<size_t>( side ) * side );
	for ( int y = 0; y < side; ++y )
		for ( int x = 0; x < side; ++x )
		{
			const int sx = generated ? static_cast<int>( ( static_cast<int64_t>( x ) * 2 + 1 ) * image->width / ( side * 2 ) ) : x;
			const int sy = generated ? static_cast<int>( ( static_cast<int64_t>( y ) * 2 + 1 ) * image->height / ( side * 2 ) ) : y;
			const auto* p = image->pixels.data() + ( static_cast<size_t>( sy ) * image->width + sx ) * stride;
			pixels[static_cast<size_t>( side - 1 - y ) * side + x] =
				0xff000000u | ( static_cast<DWORD>( p[0] ) << 16 ) | ( static_cast<DWORD>( p[1] ) << 8 ) | p[2];
		}
	const long handle = mc2::textures::fromPixels( pixels.data(), gos_Texture_Solid, 0, side );
	if ( generated )
		generatedCache[path] = std::move( pixels );
	return handle;
}

long	MissionBriefingScreen::getMissionTGA( const char* missionName, bool swizzleForImGui, const mc2::campaign_preview::Plan* plan )
{
	if ( !missionName )
		return 0;

	// do I need to open the file?  I guess so, if this proves too slow,
	// it could be done when a stage is completed
	FullPathFileName path;
	path.init( missionPath, missionName, ".pak" );

    // A campaign in another mod folder names its own sources (code/campaign_preview.h); otherwise the mounted files answer.
    const std::string preview = plan ? plan->png.generic_string() : "data/art/missionmaps/" + std::filesystem::path(missionName).stem().string() + ".png";
    const std::string pak = plan ? plan->pak.generic_string() : std::string( path );
    // A campaign's own PAK beats a base preview, just as a mod atlas beats a split icon.
    if ( !preview.empty() && fileExists(preview.c_str()) && ( plan || LookupModPriority(preview.c_str()) <= LookupModPriority(path) ) ) {
        if ( const long handle = previewTextureFromImage( preview, false ) )
            return handle;
    }
    if ( !pak.empty() )
        if ( const long handle = pakThumbnail( pak, missionName ) )
            return handle;

    // No authored thumbnail (MC2X mission paks keep metadata in packet 3): generate one from the mission's terrain colour map.
    std::string colormap = plan ? plan->colormap.generic_string() : std::string();
    if ( !plan )
    {
        FitIniFile fit;
        FullPathFileName fitPath;
        fitPath.init( missionPath, missionName, ".fit" );
        char colorName[256] = "";
        if ( NO_ERR == fit.open( fitPath ) && NO_ERR == fit.seekBlock( "ColorMap" ) )
            fit.readIdString( "ColorMapName", colorName, sizeof( colorName ) - 1 );
        const std::string base = std::string( "data/textures/" ) + ( colorName[0] ? colorName : std::filesystem::path( missionName ).stem().string().c_str() );
        for ( const char* suffix : { ".burnin.jpg", ".burnin.tga", ".tga", ".jpg", ".png" } )
            if ( colormap.empty() && fileExists( ( base + suffix ).c_str() ) )
                colormap = base + suffix;
    }
    return colormap.empty() ? 0 : previewTextureFromImage( colormap, true );
}

// The 128x128 TGA thumbnail in packet 3 of a mission pak; 0 when the pak has none.
static long pakThumbnail( std::string_view pakFile, std::string_view missionName )
{

    // CreateFile lock-check removed: it used the raw path and bypassed the mod overlay,
    // causing preview to fail for campaign mod .pak files. PacketFile::open handles open failure.

	// read the tga out of the pak file
	PacketFile file;
	if ( NO_ERR == file.open( std::string( pakFile ).c_str() ) ) // in case file has just been created
	{
		if ( file.getNumPackets() > 3 )
		{

			file.seekPacket(3);
			long size = file.getPacketSize( );

			// sebi 2026-04-21: Wolfman MC2X mission .pak files store something
			// other than a TGA in packet 3 (often ~8 bytes of metadata). Guard
			// against too-small packets before treating the buffer as a header
			// — previously the width/height read overran and we invoked
			// textureFromMemory with width=0, crashing at the next get_gosTextureHandle.
			if (size < static_cast<long>(sizeof(TGAFileHeader)))
			{
				{
					char _cbbuf[256];
					mc2::fmt::to_buf(_cbbuf,
						"[MISSION] skipping thumbnail for '{}': packet3 size={:d} < TGA header",
						mc2::fmt::safe(std::string(missionName).c_str()), mc2::fmt::as_i32(size));
					puts(_cbbuf); fflush(stdout); crashbundle_append(_cbbuf);
				}
				return 0;
			}

			auto mem = std::make_unique_for_overwrite<BYTE[]>(size);

			if ( file.readPacket( 3, mem.get() ) != size )
			{
				mem.reset();
				return 0;
			}

			TGAFileHeader* pHeader = reinterpret_cast<TGAFileHeader*>(mem.get());
			long bmpWidth = pHeader->width;
			long bmpHeight = pHeader->height;

			if (bmpWidth <= 0 || bmpHeight <= 0)
			{
				{
					char _cbbuf[256];
					mc2::fmt::to_buf(_cbbuf,
						"[MISSION] skipping thumbnail for '{}': invalid dims {:d}x{:d}",
						mc2::fmt::safe(std::string(missionName).c_str()), mc2::fmt::as_i32(bmpWidth), mc2::fmt::as_i32(bmpHeight));
					puts(_cbbuf); fflush(stdout); crashbundle_append(_cbbuf);
				}
				mem.reset();
				return 0;
			}

			if ( !mc2::caps::thumbnailFits( size - static_cast<long>( sizeof( TGAFileHeader ) ), bmpWidth, bmpHeight, pHeader->pixel_depth ) )
			{
				{
					char _cbbuf[256];
					mc2::fmt::to_buf(_cbbuf,
						"[MISSION] skipping thumbnail for '{}': {:d}x{:d}x{:d} exceeds packet3 size={:d}",
						mc2::fmt::safe(std::string(missionName).c_str()), mc2::fmt::as_i32(bmpWidth), mc2::fmt::as_i32(bmpHeight),
						mc2::fmt::as_i32(pHeader->pixel_depth), mc2::fmt::as_i32(size));
					mc2::fmt::print_err("{}\n", _cbbuf); crashbundle_append(_cbbuf);
				}
				mem.reset();
				return 0;
			}

			flipTopToBottom( reinterpret_cast<BYTE*>((pHeader + 1)), pHeader->pixel_depth, bmpWidth, bmpHeight );

			// MERGE-CONFLICT-UI-PHASE1: both sides independently added alpha-opaque
			// stamping for the same root cause (baked tacmap water/cement cells carry
			// alpha=0, which the legacy GameOS Solid path ignores but which renders as
			// solid black / transparent black through other consumers).
			//   ours  (engine, gos_terrain/HUD tacmap parity): unconditionally OR's
			//     0xff000000 into every 32-bit pixel (DWORD-wise), independent of
			//     channel order, mirroring makeKindaSolid so the briefing minimap
			//     doesn't render black water like the HUD tacmap used to.
			//   theirs (ImGui bridge): only forces alpha (byte index 3) when
			//     swizzleForImGui is requested, reasoning that pak TGA channel order
			//     already matches ImGui's .rgba sampling and only alpha needs fixing.
			// Keeping ours' unconditional stamp (byte-identical outcome for the
			// alpha channel either way -- forcing 0xff via OR into the top byte vs.
			// forcing byte[3]=0xff are equivalent for a 32bpp DWORD pixel) so the
			// legacy non-ImGui render path (swizzleForImGui=false) also gets the fix,
			// which theirs' version does not cover.
			if ( pHeader->pixel_depth == 32 )
			{
				DWORD* px = reinterpret_cast<DWORD*>((pHeader + 1));
				const long pxCount = bmpWidth * bmpHeight;
				for ( long p = 0; p < pxCount; ++p )
					px[p] |= 0xff000000;
			}

			// set up the texture
			long tmpMapTextureHandle = mc2::textures::fromPixels( reinterpret_cast<DWORD*>((pHeader+1)), gos_Texture_Solid, 0, bmpWidth );

			mem.reset();

			return tmpMapTextureHandle;
		}
	}

	return 0;


}

void MissionBriefingScreen::begin()
{
	missionListBox.removeAllItems( true );

	runTime = 0;
	bClicked = 0;

	statics[VIDEO_SCREEN].setColor( 0 );

	for (auto & objectiveButton : objectiveButtons)
		objectiveButton.reset();
	for ( int mi = 0; mi < MAX_OBJECTIVES; mi++ )
		objMarkerFx[mi] = objMarkerFy[mi] = -1.f;
	dropZoneFx = dropZoneFy = -1.f;
	// need to set up all pertinent mission info
	const std::string missionName = LogisticsData::instance->getCurrentMission();


	long tmpMapTextureHandle = getMissionTGA( missionName.c_str(), true );
	statics[MAP_INDEX].setTexture( tmpMapTextureHandle );
	const float mapEdge = statics[MAP_INDEX].getFileHeight() - 1.f;
	statics[MAP_INDEX].setUVs( 0, mapEdge, mapEdge, 0 );
	statics[MAP_INDEX].setColor( 0xffffffff );
	// The legacy statics[MAP_INDEX] is not drawn on the defs page; route the minimap
	// into the defs map image. getMissionTGA returns an legacy texture manager node (not a
	// raw gos handle), so inject it as a texture NODE: drawUiImageElement resolves +
	// GL-uploads it each frame via get_gosTextureHandle (setElementTextureNode also
	// handles the pak TGA's V-flip). A raw gos-override skips the upload -> no GL name.
	setDefsElementTextureNode( "game.mcl_mn.image.describes_area_that_mission_map_goes_into", tmpMapTextureHandle );


	// need to get all the objectives and stuff
	FullPathFileName fitPath;
	fitPath.init( missionPath, missionName.c_str(), ".fit" );
	FitIniFile fitFile;
	if ( NO_ERR != fitFile.open( fitPath ) )
	{
		briefingTabs = {};
		activeTab = 0;
		tabHitCount = 0;
		syncObjectivesToDefs( true );
		status = RUNNING;
		return;
	}

	long turned = 0;
	if ( NO_ERR == fitFile.seekBlock( "TacMap" ) ) fitFile.readIdLong( "Rotate45", turned );
	mapTurned = turned == 1;

	fitFile.seekBlock( "MissionSettings" );

	long result = fitFile.seekBlock( "MissionSettings" );
	Assert( result == NO_ERR, 0, "Coudln't find the mission settings block in the mission file" );

	bool bRes;
	result = fitFile.readIdBoolean( "MissionNameUseResourceString", bRes );
	Assert( result == NO_ERR, 0, "couldn't find the MissionNameUseResourceString" );
	if ( bRes )
	{
		unsigned long ulRes;
		result = fitFile.readIdULong( "MissionNameResourceStringID", ulRes );
		Assert( result == NO_ERR, 0, "couldn't find the MissionNameResourceStringID" );
		addItem(ulRes, 0xff005392, -1);
	}
	else
	{
		char missionName[256] = { 0 };
		fitFile.readIdString( "MissionName", missionName, 255 );
		addLBItem( missionName, 0xff005392, -1 );

	}

	addItem(IDS_MN_DIVIDER, 0xff005392, -1);

	// put in primary objectives
	fitFile.seekBlock( "Team0Objectives" );
	unsigned long objectiveCount;
	fitFile.readIdULong( "NumObjectives", objectiveCount );
	bool bHasSecondary = 0;
	int count = 0;

	fitFile.seekBlock( "Terrain" );
	float terrainExtentX;
	float terrainExtentY;
	fitFile.readIdFloat( "TerrainMinX", terrainExtentX );
	if ( !terrainExtentX )
		terrainExtentX = 120 * 128;
	fitFile.readIdFloat( "TerrainMinY", terrainExtentY );
	if ( !terrainExtentY )
		terrainExtentY = 120 * 128;

	CObjectives Objectives(0/*alignment*/);
	/*Note that ObjectManager is probably NULL as these objectives are read, so it's not
	cool to call any of the Status() functions of this instance of objectives (access violation
	may ensue).*/
	Objectives.Read(&fitFile);
	mc2::loaddetail::cacheGoalsFrom( Objectives, missionName );

	gosASSERT( Objectives.Count() < MAX_OBJECTIVES );

	int buttonCount = 0;

	for ( int j = 1; j < 3; j++ )
	{
		buttonCount = 0;
		int i = 0;
		for ( CObjective *pObjective : Objectives )
		{
			if ( (!pObjective->IsHiddenTrigger()) && (pObjective->IsActive()) )
			{

				if ( pObjective->Priority() == j )
				{
					if ( !mc2::caps::hasRoom( count, MAX_OBJECTIVES ) )
					{
						if ( mc2_diag::tagRequested( "MISSION" ) )
							mc2::fmt::print_err( "[MISSION] briefing objective table full ({}), extra objective skipped\n", MAX_OBJECTIVES );
						continue;
					}
					addObjectiveButton( pObjective->MarkerX(), pObjective->MarkerY(), buttonCount,pObjective->Priority(), fabs(terrainExtentX),
									fabs(terrainExtentY), pObjective->DisplayMarker());

					if ( j == 0 )
					{
						bHasSecondary = true;
						if ( i == 0 )
							addItem( IDS_MN_DIVIDER, 0xff005392, -1 );
					}

					addLBItem( pObjective->LocalizedDescription().c_str(), 0xffffffff, count );

					objectiveModels[count] = pObjective->ModelName();
					modelTypes[count] = pObjective->ModelType();

					modelColors[count][0] = pObjective->ModelBaseColor();
					modelColors[count][1] = pObjective->ModelHighlightColor();
					modelColors[count][2] = pObjective->ModelHighlightColor2();
					modelScales[count] = pObjective->ModelScale();

					count++;
				}
			}
			if ( pObjective->Priority() == j )
				buttonCount++;
			i++;
		}
	}

	addItem( IDS_MN_DIVIDER, 0xff005392, -1 );

	fitFile.seekBlock( "MissionSettings" );

	char blurb[4096] = { 0 };
	result = fitFile.readIdString("Blurb", blurb, 4095 );

	bool tmpBool = false;
	result = fitFile.readIdBoolean("BlurbUseResourceString", tmpBool);
	if (NO_ERR == result && tmpBool )
	{
		unsigned long tmpInt = 0;
		result = fitFile.readIdULong("BlurbResourceStringID", tmpInt);
		if (NO_ERR == result)
		{
			cLoadString( tmpInt, blurb, 2047 );
		}
	}


	if ( blurb[0] )	// a missing or empty Blurb adds no blank row
		addLBItem( blurb, 0xff005392, -1 );

	// MCO's extra briefing text: Blurb3 / Blurb4 / Blurb5 (story continuation, tactical information, story). Stock missions have none.
	auto readBlurb = [&]( std::string_view key ) -> std::string
	{
		char text[4096];
		text[0] = 0;
		const std::string id( key );
		fitFile.seekBlock( "MissionSettings" );
		if ( const long err = fitFile.readIdString( id.c_str(), text, 4095 ); NO_ERR != err )
		{
			if ( err == BUFFER_TOO_SMALL && mc2_diag::tagRequested( "BRIEFING" ) ) MC2_LOG(Ui, Warn, "[BRIEFING] {} is longer than 4095 bytes and is dropped", key);
			return {};
		}
		bool useString = false;
		if ( NO_ERR == fitFile.readIdBoolean( ( id + "UseResourceString" ).c_str(), useString ) && useString )
		{
			unsigned long stringId = 0;
			if ( NO_ERR == fitFile.readIdULong( (std::string( key ) + "ResourceStringID").c_str(), stringId ) )
				cLoadString( stringId, text, 4095 );
		}
		return text;
	};
	{
		const std::string b3 = readBlurb( "Blurb3" ), b4 = readBlurb( "Blurb4" ), b5 = readBlurb( "Blurb5" );
		briefingTabs = mc2::economy::briefingTabs( b3, b4, b5 );
	}
	activeTab = 0;
	tabHitCount = 0;

	// Route the objectives into the defs GuiList, then keep the listbox populated (the
	// auto-cycle highlight logic reads its items) but move it off-screen so the legacy
	// aListBox doesn't render over the defs list.
	syncObjectivesToDefs( true );
	setDefsListKeyboard( "game.mcl_mn.list.mission_objectives", false, true );
	missionListBox.moveTo( -9000, -9000 );

	int RP = LogisticsData::instance->getCBills();
	char text[32];
	{
		const std::string money = mc2::shell::grouped( std::to_string( RP ) ) + " ";
		mc2::fmt::to_buf( text, "{}", money.c_str() );
	}
	textObjects[RP_INDEX].setText( text );
	setDefsElementText( "game.mcl_mn.text.cbills_text", text );

	// need to find a drop zone, because our designers were never convinced to place
	// 'em explicitly, we need to do it for them
	int i = 1;
	while( true )
	{
		char blockName[32];
		mc2::fmt::to_buf( blockName, "Part{:d}", mc2::fmt::as_i32(i) );
		i++;
		if ( NO_ERR != fitFile.seekBlock( blockName ) )
			break;

		bool bPlayer = 0;
		fitFile.readIdBoolean( "PlayerPart", bPlayer );

		if ( bPlayer )
		{
			float fX;
			float fY;

			fitFile.readIdFloat( "PositionX", fX );
			fitFile.readIdFloat( "PositionY", fY );

			setupDropZone( fX, fY, fabs(terrainExtentX), fabs(terrainExtentY) );

			break;
		}
	}

	statics[BUTTON_TEXT].showGUIWindow( 0 );
	status = RUNNING;

}

void MissionBriefingScreen::setupDropZone( float fX, float fY, float mapWidth, float mapHeight )
{
	dropZoneButton = statics[BUTTON_TEXT];

	float bmpX = statics[MAP_INDEX].width();
	float bmpY = statics[MAP_INDEX].height();

	// in terms of map, this is where the button goes
	float xLoc = fX/mapWidth * bmpX/2.f;
	float yLoc = -fY/mapHeight * bmpY/2.f;

	// offset by the map...
	xLoc += statics[MAP_INDEX].globalX() + bmpX/2.f;
	yLoc += statics[MAP_INDEX].globalY() + bmpY/2.f;

	dropZoneButton.resize( 18, 18 );
	dropZoneButton.setUVs( 100, 100, 118, 118);

	dropZoneButton.moveTo( xLoc, yLoc );
	dropZoneButton.showGUIWindow( true );
	dropZoneFx = ( fX / mapWidth + 1.f ) * 0.5f;
	dropZoneFy = ( -fY / mapHeight + 1.f ) * 0.5f;
	if ( mapTurned ) TacMap::turn45( dropZoneFx, dropZoneFy );


}

void MissionBriefingScreen::syncObjectivesToDefs( bool setItems )
{
	std::vector<std::string>  objLines;
	std::vector<unsigned int> objColors;
	const long selected = missionListBox.GetSelectedItem();
	for ( long i = 0; i < missionListBox.GetItemCount(); ++i )
	{
		aTextListItem* pItem = static_cast<aTextListItem*>(missionListBox.GetItem( i ));
		if ( !pItem ) continue;
		const bool active = i == selected && pItem->getID() >= 0;
		std::string clean = cleanBriefingText( pItem->getText() );
		// every goal keeps one indent: the mark has a column of its own, and the goals without it stand on spaces of the same width
		if ( pItem->getID() >= 0 )
			clean = ( active ? std::string( "> " ) : objectiveMarkPad() ) + clean;
		const unsigned int color = active ? static_cast<unsigned int>(kActiveObjectiveColor) : static_cast<unsigned int>(pItem->getColor());
		// BRIEFING-WRAP-1: wrap with the defs GuiList's OWN pixel metrics (same
		// font/size/row width the renderer uses) so each pushed line is exactly
		// one visual line. The old fixed 88-char wrap produced lines wider than
		// the row rect; DrawUiText then re-wrapped them INSIDE the one-line-high
		// row and the spill painted under the next row (overlapping paragraphs).
		std::vector<std::string> wrapped;
		if ( wrapDefsListText( "game.mcl_mn.list.mission_objectives", clean, wrapped ) )
		{
			if ( wrapped.empty() )
				wrapped.push_back( std::string() );
			for ( const std::string& line : wrapped )
			{
				objLines.push_back( line );
				objColors.push_back( color );
			}
		}
		else
		{
			appendWrapped( objLines, objColors, clean, color, 88 );
		}
	}
	if ( setItems )
		setDefsListItems( "game.mcl_mn.list.mission_objectives", objLines );
	setDefsListItemColors( "game.mcl_mn.list.mission_objectives", objColors );
}

// The tab row sits on the stock page's empty strip above the text list.
void MissionBriefingScreen::drawBriefingTabs()
{
	float lx, ly, lw, lh;
	tabHitCount = 0;
	if ( !getDefsElementScreenRect( "game.mcl_mn.list.mission_objectives", lx, ly, lw, lh ) || lw <= 0.f )
		return;
	const float scale = lw / 340.f;                     // the page lays the list out 340 wide
	const float tabH = 22.f * scale, gap = 4.f * scale, y = ly - tabH - 4.f * scale;
	struct Tab { int id; const char* label; };
	Tab tabs[3];
	int n = 0;
	tabs[n++] = { 0, "BRIEFING" };
	if ( briefingTabs.hasStory() )
		tabs[n++] = { 1, "STORY" };
	if ( briefingTabs.hasTactical() )
		tabs[n++] = { 2, "TACTICAL INFO" };
	// The page's own list header ("M...") starts just left of the strip: black it out so no fragment peeks past the first tab.
	GuiRuntime::DrawUiRect( lx - 10.f * scale, y, 10.f * scale, tabH, 0xff000000, true );
	const float tabW = ( lw - gap * ( n - 1 ) ) / n;
	for ( int i = 0; i < n; i++ )
	{
		const float x = lx + i * ( tabW + gap );
		const bool active = tabs[i].id == activeTab;
		drawDefsButtonArt( "game.mcl_mn.button.main_menu_button", x, y, tabW, tabH,
			tabs[i].label, static_cast<int>( 16.f * scale + 0.5f ), active );
		tabHits[tabHitCount++] = { tabs[i].id, x, y, tabW, tabH };
	}
}

// Fill the text list with the selected tab's text (the briefing tab restores the objectives list).
void MissionBriefingScreen::applyBriefingTab()
{
	if ( activeTab == 0 )
	{
		syncObjectivesToDefs( true );
		return;
	}
	const std::string& body = activeTab == 1 ? briefingTabs.story : briefingTabs.tactical;
	std::string clean;
	for ( const char c : body )
		if ( c != '\x5c' )   // the briefing text format's line-continuation backslash is dropped
			clean.push_back( c );
	std::vector<std::string> lines;
	std::vector<unsigned int> colors;
	std::vector<std::string> wrapped;
	if ( wrapDefsListText( "game.mcl_mn.list.mission_objectives", clean, wrapped ) )
	{
		for ( const std::string& line : wrapped )
		{
			lines.push_back( line );
			colors.push_back( 0xff005392 );
		}
	}
	else
		appendWrapped( lines, colors, clean, 0xff005392, 88 );
	setDefsListItems( "game.mcl_mn.list.mission_objectives", lines );
	setDefsListItemColors( "game.mcl_mn.list.mission_objectives", colors );
}

void MissionBriefingScreen::addObjectiveButton( float fX, float fY, int count, int priority,
											   float mapWidth, float mapHeight, bool display )
{
	float lineOffset = 0;
	if ( priority == 1 )
	{
		count += 12;
	}



	float bmpX = statics[MAP_INDEX].width();
	float bmpY = statics[MAP_INDEX].height();

	// in terms of map, this is where the button goes
	float xLoc = fX/mapWidth * bmpX/2.f;
	float yLoc = -fY/mapHeight * bmpY/2.f;

	// offset by the map...
	xLoc += statics[MAP_INDEX].globalX() + bmpX/2.f;
	yLoc += statics[MAP_INDEX].globalY() + bmpY/2.f;

	auto pButtonText = std::make_unique<aObject>();
	*pButtonText = statics[BUTTON_TEXT];
	if (display)
		pButtonText->showGUIWindow( true );
	else
		pButtonText->showGUIWindow( false );

	// need to reset the uv's based on count....
	float textWidth = pButtonText->width();
	float textHeight = pButtonText->height();

	lineOffset *= textHeight;

	int itemsPerLine = 128/textWidth;

	int iIndex = count % itemsPerLine;
	int jIndex = count / itemsPerLine;

	pButtonText->setUVs( iIndex * textWidth, jIndex * textHeight + lineOffset,
						 (iIndex+1) * textWidth, (jIndex+1) * textHeight + lineOffset );

	pButtonText->moveTo( xLoc, yLoc );
	pButtonText->setColor( 0xffffffff );
	int i = 0;
	for ( i = 0; i < MAX_OBJECTIVES; i++ )
	{
		if ( !objectiveButtons[i])
		{
			objectiveButtons[i] = std::move(pButtonText);
			if ( !display ) break;
			// map-fraction (0..1) of this marker, for drawing on the scaled defs map.
			objMarkerFx[i] = ( fX / mapWidth + 1.f ) * 0.5f;
			objMarkerFy[i] = ( -fY / mapHeight + 1.f ) * 0.5f;
			if ( mapTurned ) TacMap::turn45( objMarkerFx[i], objMarkerFy[i] );
			break;
		}
	}

	// Too many objectives: pButtonText still owns the button and frees it here.
}

/*int MissionBriefingScreen::addLBItem( FitIniFile& file, const char* itemName, unsigned long color, int ID)
{
	char buffer[1024];
	file.readIdString( itemName, buffer, 1023 );
	return addLBItem( buffer, color, ID);
}*/

int MissionBriefingScreen::addLBItem( const char* text, unsigned long color, int ID)
{
	aTextListItem* pEntry = new aTextListItem( IDS_MN_LB_FONT );	// raw: the list box takes ownership in AddItem
	pEntry->setID( ID );
	pEntry->resize( missionListBox.width() - missionListBox.getScrollBarWidth() - 10,
		pEntry->height() );
	pEntry->setText( text );
	pEntry->setColor( color );
	pEntry->sizeToText();
	pEntry->forceToTop(true);
	return missionListBox.AddItem( pEntry );

}

int  MissionBriefingScreen::addItem( int ID, unsigned long color, int LBid)
{

	aTextListItem* pEntry = new aTextListItem( IDS_MN_LB_FONT );	// raw: the list box takes ownership in AddItem
	pEntry->setID( LBid );
	pEntry->resize( missionListBox.width() - missionListBox.getScrollBarWidth() - 10,
		pEntry->height() );
	pEntry->setText( ID );
	pEntry->setColor( color );
	return missionListBox.AddItem( pEntry );

}


void MissionBriefingScreen::end()
{
//	statics[MAP_INDEX].setTexture( (long)0 );
// 	statics[MAP_INDEX].setColor( 0 );

	camera.setMech( nullptr );

}

int MissionBriefingScreen::handleMessage( unsigned long msg, unsigned long who )
{
	switch( who )
	{
	case MB_MSG_NEXT:
		status = NEXT;
		break;

	case MB_MSG_PREV:
		status = PREVIOUS;
		break;

	case MN_MSG_PLAY:
		tourRequest = MN_MSG_PLAY;
		break;
	case MN_MSG_STOP:
		tourRequest = MN_MSG_STOP;
		break;

	case MN_MSG_PAUSE:
		tourRequest = MN_MSG_PAUSE;
		break;

	case MB_MSG_MAINMENU:
		status = MAINMENU;
		break;
	}

	return 0;

}




//*************************************************************************************************
// end of file ( MissionBriefingScreen.cpp )
