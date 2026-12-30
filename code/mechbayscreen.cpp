/*************************************************************************************************\
MechBayScreen.cpp			: Implementation of the MechBayScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include "mechbayscreen_internal.h"
#include "logistics_blank_rects.h"
#include "dropweight_rules.h"
#include "campaign_shell.h"
#include "../gui/PlayerChrome.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include <tracy/Tracy.hpp>


MechBayScreen* MechBayScreen::s_instance = nullptr;



MechBayScreen::MechBayScreen() : mechListBox( 1, 0 )
{
	pCurMech = nullptr;
	pIcons = nullptr;
	status = LogisticsScreen::RUNNING;
	s_instance = this;
	forceGroupCount = 0;
	mechCamera = std::make_unique_for_overwrite<SimpleCamera>();

	addWeightAmount = 0;
	removeWeightAmount = 0;
	pDragMech = nullptr;
	dragLeft = 0;

	helpTextArrayID = 13;

}

MechBayScreen::~MechBayScreen()
{
	if ( mechCamera )
		mechCamera.reset();

	if ( pIcons )
		pIcons.reset();

	mechListBox.destroy();
}
void MechBayScreen::init(FitIniFile* file)
{
	// init button, texts, statics, rects
	setLayoutNeeds( { "mcl_mb_layout.fit", 68, 24, 7, 0, 15, false } ); // stock element counts; see LayoutNeeds
	LogisticsScreen::init( *file, "MechBayStatic", "MechBayTextEntry", "MechBayRect", "MechBayButton" );
	defsHelpTextKey = "game.mcl_mb_layout.text.help_text";
	fitPath = file->getFilename();
	classicStyle = !mc2::options::current().mechBayExperimental;
	MC2_LOG(Ui, Info, "mechbay: layout={}", classicStyle ? "CLASSIC" : "EXPERIMENTAL");
	if ( classicStyle )
		loadDefsPageVariant( fitPath.c_str(), "_classic" );

	// The legacy widgets ride on their page elements: the owner's 11-28 page moves them, the classic page keeps the stock rects.
	static constexpr const char* kRectKeys[] = { "rect.mech_storage_box", "rect.outline_pixel_line",
		"rect.for_mech_picture_right_bracket", "rect.component_info_box" };
	for ( int i = 0; i < 4 && i < rectCount && !classicStyle; ++i )
		placeOnDefsElement( rects[i], std::string( "game.mcl_mb_layout." ) + kRectKeys[i] );

	// The CLASSIC page narrowed the storage box art; the list (and its scrollbar) follows that rect, not the stock one.
	if ( classicStyle )
		placeOnDefsElement( rects[0], "game.mcl_mb_layout.rect.mech_storage_box" );

	// initialize the list box
	mechListBox.init();
	mechListBox.setHelpID( IDS_HELP_MECHSTORAGE );

	loadoutListBox.init( rects[3].left(), rects[3].top(), rects[3].width(), rects[3].height() );

	// fill the mech list box
	(static_cast<aObject*>(&mechListBox))->init( rects[0].left(), rects[0].top(), rects[0].width(), rects[0].height() );

	// initialize little icons
	FitIniFile iconFile;
	char path[256];
	strcpy( path, artPath );
	strcat( path, "mcl_gn_deploymentteams.fit" );
	(void)S_strlwr( path );
	if ( NO_ERR != iconFile.open( path ) )
	{
		// A half set-up bay (no icons, meters or camera) cannot be made safe: name the stock file instead.
		STOP(( "couldn't open the stock file %s", path ));
	}
	// MechBayStatic48..59 ("dep team combo item N") are the page's twelve deployment slots: the cards sit in them.
	std::array<std::array<long,4>,12> slots{};
	const bool onGrid = getDefsDeploymentSlots( "game.mcl_mb_layout", slots );
	LogisticsMechIcon::init(iconFile, onGrid ? slots[0].data() : nullptr);
	pIcons = std::make_unique_for_overwrite<LogisticsMechIcon[]>(ICON_COUNT);

	int count = 0;


	long x = 0;
	long y = 0;

	for ( int j = 0; j < ICON_COUNT_Y; j++ )
	{
        int i = 0;
		for ( ; i < ICON_COUNT_X; ++i )
		{
			if ( onGrid )
			{
				x = slots[count][0] - slots[0][0];
				y = slots[count][1] - slots[0][1];
			}
			if ( classicStyle && onGrid ) pIcons[count].fitBayLabels();
			pIcons[count].setMech( nullptr );
			pIcons[count].move( x, y );
			x+= pIcons[count].width();
			x+=4;

			count++;
		}

		if (count > 0)
			y+= pIcons[count - 1].height();
		y += 5;
		x = 0;
	}
	
	mechListBox.setScrollBarOrange();


	// initialize the attribute meeters
	attributeMeters[0].init( file, "AttributeMeter0" );
	attributeMeters[1].init( file, "AttributeMeter1" );
	attributeMeters[2].init( file, "AttributeMeter2" );
	static constexpr const char* kMeterKeys[] = { "game.mcl_mb_layout.meter.for_armor", "game.mcl_mb_layout.meter.for_speed",
		"game.mcl_mb_layout.meter.for_jump_distance" };
	for ( int i = 0; i < 3; ++i )
	{
		long mx = 0, my = 0, mw = 0, mh = 0;
		if ( getDefsElementPageRect( kMeterKeys[i], mx, my, mw, mh ) )
			attributeMeters[i].place( mx, my, mw, mh );
	}


	dropWeightMeter.init( file, "DropWeightMeter" );
	{
		// The arc art's neighbours in its sheet are the magenta key; bilinear sampling at the rect edge drew them as thin pink lines.
		float u0, v0, u1, v1;
		dropWeightMeter.getUVs( u0, v0, u1, v1 );
		const float fw = 115.f / ( u1 - u0 );	// the sheet's logical width: the art is 115 texels wide
		dropWeightMeter.setUVs( u0 * fw - .1f + 1.f, v0 * fw - .1f + 1.f, u1 * fw - .1f - 1.f, v1 * fw - .1f - 1.f );
	}
	// The difficulty line sits in the empty strip of the bottom bar between BACK and NEXT, in the style of an existing bay label.
	difficultyText = textObjects[11];
	const aButton* back = getButton( MB_MSG_PREV );
	if ( classicStyle )
	{
		// A short classic layout has no BACK button: the line stays where the file placed it.
		if ( back )
		{
			difficultyText.moveTo( back->globalX() + static_cast<long>(back->width()) + 14, back->globalY() + 12 );
			difficultyText.resize( 440, 18 );
		}
	}
	else
	{
		// owner layout 11-28: the line sits under the team-weight panel, on the panel's edges
		long tx = 346, ty = 116, tw = 188, th = 76;
		getDefsElementPageRect( "game.mcl_mb_layout.rect.team_weight", tx, ty, tw, th );
		difficultyText.moveTo( tx, ty + th + 4 );
		difficultyText.resize( tw, 20 );
	}
	long rayX = 0, rayY = 0;
	file->readIdLong( "RayCenterX", rayX );
	file->readIdLong( "RayCenterY", rayY );
	const float sourceWidth = dropWeightMeter.width();
	const float sourceHeight = dropWeightMeter.height();
	const float pivotX = rayX - dropWeightMeter.globalX();
	const float pivotY = rayY - dropWeightMeter.globalY();
	placeOnDefsElement( dropWeightMeter, "game.mcl_mb_layout.list.list" );
	const float sx = dropWeightMeter.width() / sourceWidth;
	const float sy = dropWeightMeter.height() / sourceHeight;
	weightCenterX = dropWeightMeter.globalX() + pivotX * sx;
	weightCenterY = dropWeightMeter.globalY() + pivotY * sy;
	weightRadiusX = 50.f * sx;
	weightRadiusY = 50.f * sy;
	file->readIdLong( "RayStartColor ", weightStartColor );
	file->readIdLong( "RayEndColor ", weightEndColor );

	file->seekBlock( "weightAddAnimation" );
	addWeightAnim.init( file, "" );

	file->seekBlock( "weightRemoveAnimation" );
	removeWeightAnim.init( file, "" );

	file->seekBlock( "FRectAnim" );

	mechCamera->init( rects[1].left(), rects[1].top(), rects[2].right(), rects[1].bottom() );

	
	
	for ( int i= 0; i < buttonCount; i++ )
		buttons[i].setMessageOnRelease();


	textObjects[7].setText( "" );
	textObjects[8].setText( "" );
	textObjects[9].setText( "" );
	textObjects[10].setText( "" );
	textObjects[11].setText( "" );
	textObjects[12].setText( "" );
	textObjects[14].setText( "" );
	for (auto & attributeMeter : attributeMeters)
	{
		attributeMeter.setValue(0);
	}
	setMech( nullptr, 0 );

}

void MechBayScreen::reloadStyle()
{
	styleReloadPending = false;
	char path[256];
	strcpy( path, artPath );
	strcat( path, "mcl_mb_layout.fit" );
	FitIniFile file;
	if ( NO_ERR != file.open( path ) )
		return;
	init( &file );
	file.close();
	begin();
}

void MechBayScreen::begin()
{
	ZoneScopedN("MechBayScreen::begin");
	status = RUNNING;

	pDragMech = nullptr;

	// A saved game that came back with changes (stock loadouts, mechs that could not be restored) says so here, the first screen after the load.
	const std::string loadNotice = LogisticsData::instance->takeLoadNotice();
	if ( !loadNotice.empty() && mc2::gate::get<"MC2_SOAK_AUTOWIN">() )   // the soak walk must not be blocked by a modal
		mc2::fmt::print_err( "[LOADOUT_MIGRATE] load-notice-skipped-soak {}\n", loadNotice );
	else if ( !loadNotice.empty() )
	{
		LogisticsOneButtonDialog::instance()->setText( loadNotice.c_str() );
		LogisticsOneButtonDialog::instance()->begin();
		noticeOpen = true;
		mc2::fmt::print_err( "[LOADOUT_MIGRATE] load-notice-shown {}\n", loadNotice );
	}

	mechListBox.removeAllItems( true );
	reinitMechs();	

	int mechCount[256];
	memset( mechCount, 0, sizeof ( int ) * 256 );

	bool bCurMechIsValid = 0;

	// initialize both the inventory and icon lists
	auto mechList = LogisticsData::instance->getInventory();
	
	for (auto & mechElem : mechList)
		{
			if ( mechElem == pCurMech )
				bCurMechIsValid = true;

			if ( !mechElem->getForceGroup() )
			{
				bool bFound = 0;

				for ( int i = 0; i < mechListBox.GetItemCount(); i++ )
				{
					if ( (static_cast<MechListBoxItem*>(mechListBox.GetItem(i)))->getMech()->getVariant()
						== mechElem->getVariant() )
						bFound = true;
				}

				if ( !bFound )
				{
					MechListBoxItem* item = new MechListBoxItem( mechElem, 1, false );
					mechListBox.AddItem( item );
				}

			}
		}

	
	
	// reset the old mech to NULL to make sure everything gets set
	
	mechListBox.setOrange( true );

	if ( !pCurMech || !bCurMechIsValid )
	{
		setMech( nullptr );
		if ( !selectFirstFGItem() )
		{
			if ( !selectFirstViableLBMech() )
				setMech( nullptr );
		}
	}
	else
	{
		LogisticsMech* pMech = pCurMech;
		setMech( nullptr ); // need to make sure the guy is still running
		setMech( pMech );

		bool bFound = 0;
		for ( int i = 0; i < mechListBox.GetItemCount(); i++ )
		{
			MechListBoxItem* pItem = static_cast<MechListBoxItem*>(mechListBox.GetItem( i ));
			if ( pItem && pItem->getMech() == pCurMech )
			{
				mechListBox.SelectItem( i );
				bFound = true;
			}
		}

		if ( !bFound )
		{
			for ( int i = 0; i < ICON_COUNT; i++ )
			{
				if ( pIcons[i].getMech() == pMech )
				{
					pIcons[i].select( true );
					break;
				}
			}
		}
	}
	
}
void MechBayScreen::render(int xOffset, int yOffset)
{
	if ( rulesOpen )	// the dialog replaces the bay while it is up (the bay's defs page would draw over it)
	{
		GameRulesDialog::instance()->render();
		return;
	}
	// Legacy->display scale for the text bridge (crisp TTF labels on the mech-
	// storage list + deployment icons, matching the data/defs UI layer).
	// UI-ASPECT-ANCHOR-1: canvas-aware transform (scale + pad origin) so
	// bridged icons/text and preview composites line up with the defs page
	// at every aspect; full-stretch fallback when no canvas is active.
	float tbSx = 1.f, tbSy = 1.f, tbOx = 0.f, tbOy = 0.f;
	aObject::getCanvasTransform( tbSx, tbSy, tbOx, tbOy );

	// DEFS-LIST-ICONS-1: full GUI bridge (not just text). With only the text
	// bridge active the row TEXT reached the ImGui layer but every quad in the
	// MechListBoxItem widget tree — the mech silhouette icons, cost icon, row
	// outline/divider, scrollbar — went through raw gos_DrawQuads and was buried
	// under the ImGui defs page (text-only 'MECH STORAGE rows). Same fix as
	// MECH-ICON-BLANK-1 below for the deployment-slot icons. aListBox::render
	// also clips bridged edge rows to the box (DEFS-LIST-CLIP-1).
	aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
	aObject::beginTextBridge( tbSx, tbSy, 1.0f, tbOx, tbOy );
	mechListBox.move( xOffset, yOffset );
	mechListBox.render();
	mechListBox.move( -xOffset, -yOffset );
	aObject::endTextBridge();
	aObject::endGuiBridge();

	loadoutListBox.move( xOffset, yOffset );
	loadoutListBox.render();
	loadoutListBox.move( -xOffset, -yOffset );

	if ( !xOffset && !yOffset && pCurMech)
	{
		// PREVIEW-FBO-FIXED-800x600-1: Mech Bay has no defs/ImGui Gui3DView panel
		// (no hasDefsUiPage() branch, no such block in mcl_mb_layout.fit) -- but
		// GuiRuntime::Render() still composites every frame regardless, so we can
		// draw the preview via the same offscreen-FBO + ImGui-image technique used
		// for Mechlopedia, just computing the real-screen destination rect
		// ourselves (mechCamera->bounds[] is the panel rect in raw, unscaled
		// 800x600 legacy space -- mechbayscreen.cpp's mechCamera->init() call,
		// unlike mechlopedia.cpp's defs branch, never multiplies it by sx/sy) by
		// scaling with the SAME tbSx/tbSy ratio already used for the text bridge
		// above.
		mechCamera->setPreviewOffscreen( true );
		mechCamera->render();
		mechCamera->drawPreviewToPanel(
			mechCamera->bounds[0] * tbSx + tbOx, mechCamera->bounds[1] * tbSy + tbOy,
			(mechCamera->bounds[2] - mechCamera->bounds[0]) * tbSx,
			(mechCamera->bounds[3] - mechCamera->bounds[1]) * tbSy );
	}



	// DEFS-METER-BRIDGE-1: bridge the stat bars + the TEAM WEIGHT LIMIT gauge
	// onto the ImGui layer — their raw gos draws were buried under the defs page
	// (empty weight-limit box / empty bars).
	aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
	for (auto & attributeMeter : attributeMeters)
	{
		attributeMeter.render(xOffset, yOffset);
	}



	drawWeightMeter(xOffset, yOffset);
	aObject::endGuiBridge();

	LogisticsScreen::render(xOffset, yOffset);

	// MECH-ICON-BLANK-1: full GUI bridge, not just the text bridge. With the
	// data/defs replacement page active, legacy gos_DrawQuads output is buried
	// under the ImGui page — the deployment-slot icon/pilot/connector QUADS
	// were drawn but invisible while the bridged TEXT (names) showed. Routing
	// the whole icon widget tree through the gui bridge draws it on the ImGui
	// HUD layer at display scale, same as the names.
	aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
	aObject::beginTextBridge( tbSx, tbSy, 1.0f, tbOx, tbOy );
	for (int i = 0; i < ICON_COUNT; i++ )
	{
		pIcons[i].render( xOffset, yOffset );
	}
	aObject::endTextBridge();
	aObject::endGuiBridge();

	if ( MPlayer && ChatWindow::instance() )
		ChatWindow::instance()->render(xOffset, yOffset);




	if ( !classicStyle )
		mc2::logistics_blank::blankRects( mc2::logistics_blank::kBay, tbSx, tbSy, tbOx, tbOy, xOffset, yOffset );
	mc2::chrome::toggle( !classicStyle, !pDragMech && !rulesOpen && !noticeOpen, layoutFocus, tbSx, tbSy, tbOx + xOffset * tbSx, tbOy + yOffset * tbSy );

	if ( pDragMech )
	{
		aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
		dragIcon.render();
		aObject::endGuiBridge();
	}

	if ( !pDragMech && LogisticsData::instance->getForceGroup().empty() )
	{
		long rx = 19, ry = 62, rw = 322, rh = 231;
		getDefsElementPageRect( "game.mcl_mb_layout.rect.deployment_team_area_focus_rect", rx, ry, rw, rh );
		const float bw = 210.f, bh = 22.f;
		const float bx = rx + ( rw - bw ) * .5f;
		const float by = ry + rh * .5f - bh * .5f;
		int fs = static_cast<int>( 12.f * tbSy + 0.5f );
		if ( fs < 10 ) fs = 10;
		GuiRuntime::DrawUiRect( ( bx + xOffset ) * tbSx + tbOx, ( by + yOffset ) * tbSy + tbOy, bw * tbSx, bh * tbSy, 0xff000000u, true );	// opaque: the slot lines never run through the words
		GuiRuntime::DrawUiText( ( bx + xOffset ) * tbSx + tbOx, ( by + yOffset ) * tbSy + tbOy, bw * tbSx, bh * tbSy,
			mechBayEmptyTeamHint( LogisticsData::instance ), 0xffc8e100u, fs, 2, "Agency Regular" );
	}

	if ( dropweight::purchaseAvailable( MPlayer != nullptr ) )
	{	// What the two buttons cost and give back stands under them.
		const long bought = LogisticsData::instance->getDropWeightPurchases();
		const auto price = [&]( const char* key, long value, const char* sign )
		{
			long px = 0, py = 0, pw = 0, ph = 0;
			if ( !getDefsElementPageRect( key, px, py, pw, ph ) ) return;
			const float tw = 80.f, th = 18.f;
			const float tx = px + ( pw - tw ) * .5f;
			int fs = static_cast<int>( 14.f * tbSy + 0.5f );
			if ( fs < 12 ) fs = 12;
			GuiRuntime::DrawUiText( ( tx + xOffset ) * tbSx + tbOx, ( py + ph + 2 + yOffset ) * tbSy + tbOy, tw * tbSx, th * tbSy,
				( std::string( sign ) + mc2::shell::grouped( std::to_string( value ) ) ).c_str(), 0xffc8e100u, fs, 2, "Agency Regular" );
		};
		price( "game.mcl_mb_layout.button.buy_drop_weight_button", LogisticsData::instance->getDropWeightPrice(), "-" );
		if ( bought > 0 ) price( "game.mcl_mb_layout.button.refund_drop_weight_button", dropweight::priceForNext( bought - 1 ), "+" );
	}

	if ( noticeOpen )
		LogisticsOneButtonDialog::instance()->render();
}
