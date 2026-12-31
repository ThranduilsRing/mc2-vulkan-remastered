#include <algorithm>
#include <limits>
#include <memory>
#include <vector>
#include "game_rules.h"
#define SALVAGEMECHAREA_CPP
/*************************************************************************************************\
SalvageMechArea.cpp			: Implementation of the SalvageMechArea component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"salvagemecharea.h"
#include "Gates/gate.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "../gui/PlayerChrome.h"
#include"inifile.h"
#include"objmgr.h"
#include"mech.h"
#include"gvehicl.h"
#include"logisticsvariant.h"
#include"mechicon.h"
#include"logisticsdata.h"
#include "economy_rules.h"
#include "../mclib/campaign_mod_catalogue.h"
#include "team.h"
#include "../res/strings.res.h"
#include"gamesound.h"
#include"mc2str.h"
#include "Platform/StackAllocation.hpp"
#include "mc2fmt.h"
#include "prefs.h"

// Interactive cheat gates — read once at startup, default OFF
// The launcher writes these into launcher_env.json, which main() applies after static initialization, so they
// are read at first use rather than in a namespace-scope initializer.
static bool cheatInfiniteMoney() { const bool on = mc2::rules::campaignToggle("@infinite-money", mc2::gate::get<"MC2_CHEAT_INFINITE_MONEY">()); return on; }
static bool cheatSalvageAll() { const bool on = mc2::rules::campaignToggle("@salvage-all", mc2::gate::get<"MC2_CHEAT_SALVAGE_ALL">()); return on; }

std::unique_ptr<aAnimButton> SalvageListItem::templateCheckButton = nullptr;

SalvageMechArea* SalvageMechArea::instance = nullptr;

std::unique_ptr<aText>		SalvageListItem::variantNameText = nullptr;
std::unique_ptr<aText>		SalvageListItem::mechNameText = nullptr;
std::unique_ptr<aText>		SalvageListItem::weightText = nullptr;
std::unique_ptr<aText>		SalvageListItem::costText = nullptr;
std::unique_ptr<aObject>	SalvageListItem::cBillsIcon = nullptr;
std::unique_ptr<aObject>	SalvageListItem::weightIcon = nullptr;
GUI_RECT	SalvageListItem::iconRect;
GUI_RECT	SalvageListItem::rect;

std::unique_ptr<aAnimation>	SalvageListItem::s_pressedAnim = nullptr;
std::unique_ptr<aAnimation>	SalvageListItem::s_highlightAnim = nullptr;
std::unique_ptr<aAnimation>	SalvageListItem::s_normalAnim = nullptr;


constexpr auto RP_TEXTID = 3;
constexpr auto NAME_TEXTID = 0;
constexpr auto WEIGHT_TEXTID = 2;
constexpr auto ARMOR_TEXTID = 3;
constexpr auto SPEED_TEXTID = 4;
constexpr auto JUMP_TEXTID = 5;
constexpr int RANGE_TEXTID = 6;

constexpr int MECH_RECT = 6;

constexpr auto CHECK_BUTTON = 200;

// Statics of the weight, armor, speed, jump and range value icons, their common left edge, and the loadout scroll bar's frame (rect).
constexpr int VALUE_ICON_STATICS[5] = { 25, 26, 27, 28, 31 };
constexpr long VALUE_ICON_LEFT = 517;
constexpr int LOADOUT_SCROLL_RECT = 9;

// The black display of the DONE button (its text rect in the layout).
constexpr long DONE_LEFT = 637;
constexpr long DONE_TOP = 536;
constexpr long DONE_WIDTH = 105;
constexpr long DONE_HEIGHT = 29;

constexpr long ALL_FITS_LEFT = 406;
constexpr long ALL_FITS_TOP = 543;
constexpr long ALL_FITS_WIDTH = 128;
constexpr long ALL_FITS_HEIGHT = 22;

// A click on a row the money cannot pay was refused: the summary says so until the next tick changes the balance.
static bool s_refusedClick = false;

// Whole C-Bills with thousands separators, as the shop's prices.
static std::string groupedCBills( long v )
{
	std::string digits = std::to_string( v < 0 ? -v : v );
	for ( int i = static_cast<int>( digits.size() ) - 3; i > 0; i -= 3 )
		digits.insert( static_cast<std::size_t>( i ), "," );
	return v < 0 ? "-" + digits : digits;
}

// The weight and price texts have no width in the layout: the old font ends the text at their left edge, the bridge would
// draw them far off to the right. Give them the box that ends there.
constexpr long NUMBER_WIDTH = 56;
static void giveNumberBox( aText* text, long down = 0 )
{
	const long right = static_cast<long>( text->x() );
	text->moveTo( right - NUMBER_WIDTH, static_cast<long>( text->y() ) + down );
	text->resize( NUMBER_WIDTH, 16 );
}

static uint32_t salvageRangeColor( uint32_t color )
{
	if ( color == 0xff6e7c00u ) return 0xff7f9000u;
	return color == 0xffa21600u ? 0xffd45440u : color;
}

// Unit picture: through the bridge when one is active (raw triangles sit under the page), else the plain call.
static void drawUnitIcon( ForceGroupIcon* icon, float l, float t, float r, float b )
{
	float sx = 1.f, sy = 1.f, ox = 0.f, oy = 0.f;
	uint64_t tex = 0;
	float u0 = 0.f, v0 = 0.f, u1 = 0.f, v1 = 0.f;
	if ( aObject::getGuiBridgeTransform( sx, sy, ox, oy ) )
	{
		if ( icon->getUnitIconTexUV( tex, u0, v0, u1, v1 ) )
			GuiRuntime::DrawUiImage( tex, l * sx + ox, t * sy + oy, ( r - l ) * sx, ( b - t ) * sy, u0, v0, u1, v1, 0xffd0d0d0u );
	}
	else
		icon->renderUnitIcon( l, t, r, b );
}



SalvageMechScreen::SalvageMechScreen()
{
	bDone = 0;

	// this MUST be initialized
	LogisticsData::instance->init();

	helpTextArrayID = 2;

	countDownTime = .5;
	curCount = 0.0;
	previousAmount = 0;

	oldCBillsAmount  =0;

	salvageListBox.setSpaceBetweenItems( 5 );
	salvageListBox.setTopSkip( 2 );
}

SalvageMechScreen::~SalvageMechScreen()
{
	salvageListBox.destroy();	// aListBox has no destructor of its own: without this every row (and its icon slot) leaks per debrief
	SalvageListItem::s_pressedAnim.reset();
	SalvageListItem::s_pressedAnim = nullptr;
	SalvageListItem::s_highlightAnim.reset();
	SalvageListItem::s_highlightAnim = nullptr;
	SalvageListItem::s_normalAnim.reset();
	SalvageListItem::s_normalAnim = nullptr;

	SalvageListItem::templateCheckButton.reset();
	SalvageListItem::templateCheckButton = nullptr;

	SalvageListItem::weightText.reset();
	SalvageListItem::weightText = nullptr;

	SalvageListItem::costText.reset();
	SalvageListItem::costText = nullptr;

	SalvageListItem::variantNameText.reset();
	SalvageListItem::variantNameText = nullptr;

	SalvageListItem::mechNameText.reset();
	SalvageListItem::mechNameText = nullptr;

	SalvageListItem::weightIcon.reset();
	SalvageListItem::weightIcon = nullptr;

	SalvageListItem::cBillsIcon.reset();
	SalvageListItem::cBillsIcon = nullptr;



}
	
int __cdecl sortMechs( const void* pW1, const void* pW2 )
{
	BattleMech* p1 = *static_cast<BattleMech**>(const_cast<void*>(pW1));
	BattleMech* p2 = *static_cast<BattleMech**>(const_cast<void*>(pW2));

	LogisticsVariant* pV1 = LogisticsData::instance->getVariant(p1->variantName).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
	LogisticsVariant* pV2 = LogisticsData::instance->getVariant(p2->variantName).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);

	if ( pV1 && pV2 )
	{
		long cost1 = pV1->getCost();
		long cost2 = pV2->getCost();

		if ( cost1 < cost2 )
			return -1;
		else if ( cost2 < cost1 )
			return 1;
	}
		

	return 0;

}

LogisticsVariant* SalvageMechScreen::vehicleRowVariant( GroundVehicle* pVehicle )
{
	if ( !pVehicle )
		return nullptr;
	const auto& mods = LogisticsData::instance->rules().mods;
	const bool eligible = mc2::rules::salvageVehicleEligible( mc2::mods::selected( mods, "@salvage-all" ), mc2::mods::selected( mods, "@salvage-vehicles" ),
		pVehicle->isEnemy( Team::home ), pVehicle->getMoveType() == MOVETYPE_AIR, pVehicle->isDisabled(), pVehicle->isDestroyed() );
	LogisticsVariant* pVariant = eligible ? LogisticsData::instance->vehicleVariantByFitID( pVehicle->getTypeHandle() ) : nullptr;
	return mc2::rules::salvageVehicleRow( eligible, pVariant != nullptr, LogisticsData::instance->footHidden( pVariant ) ) ? pVariant : nullptr;
}

long SalvageMechScreen::vehicleRowCount()
{
	long rows = 0;
	for ( int i = 0; i < ObjectManager->numVehicles; i++ )
		if ( vehicleRowVariant( ObjectManager->getVehicle( i ) ) )
			++rows;
	return rows;
}

void SalvageMechScreen::init(FitIniFile* file)
{
	s_refusedClick = false;
	LogisticsScreen::init( *file, "SalvageAreaStatic", "SalvageAreaText", "SalvageAreaRect",
		"SalvageAreaButton" );
	
	SalvageListItem::init( file );

	for ( int i = 0; i < buttonCount; i++ )
	{
		buttons[i].setMessageOnRelease();
	}


	long left, right, top, bottom;
	file->seekBlock( "SalvageAreaRect3" );
	file->readIdLong( "Left", left );
	file->readIdLong( "Right", right );
	file->readIdLong( "Top", top );
	file->readIdLong( "Bottom", bottom );

	salvageListBox.init( left, top, right - left, bottom - top );
	textObjects[0].move( 0, 3 );
	textObjects[1].resize( right - textObjects[1].globalX(), 20 );
	textObjects[helpTextArrayID].resize( 510, ALL_FITS_TOP - textObjects[helpTextArrayID].globalY() - 2 );

	// The page is the layout the pack loads (the defs copies are pinned off): what its file cannot say is set here after the load.
	// Whole rows only at the list's lower edge: the gap between rows takes up the slack of the nearest whole row count.
	{
		const long rowH = SalvageListItem::rect.bottom - SalvageListItem::rect.top;
		const long room = ( bottom - top ) - 2;
		const long rows = std::max( 2L, ( room + rowH / 2 ) / ( rowH + salvageListBox.getSpaceBetweenItems() ) );
		const long gap = std::max( 1L, ( room - rows * rowH ) / ( rows - 1 ) );
		salvageListBox.setSpaceBetweenItems( gap );
		// The box ends where the next row would begin: no sliver of a ninth row under the eighth.
		salvageListBox.resize( right - left, 2 + rows * ( rowH + gap ) - 2 );
	}
	if ( LOADOUT_SCROLL_RECT < rectCount )
	{
		// Match the list's four-unit top inset and the scrollbar's two-unit margin.
		const auto& panel = rects[8];
		rects[LOADOUT_SCROLL_RECT].moveTo( panel.globalRight() - 17, panel.globalTop() + 6 );
		rects[LOADOUT_SCROLL_RECT].resize( 15, static_cast<long>( panel.height() ) - 8 );
	}
	// The five value icons share one left edge (the layout has them at 519 and 517).
	for ( int i : { VALUE_ICON_STATICS[0], VALUE_ICON_STATICS[1], VALUE_ICON_STATICS[2], VALUE_ICON_STATICS[3], VALUE_ICON_STATICS[4] } )
		if ( i < staticCount )
			statics[i].moveTo( VALUE_ICON_LEFT, static_cast<long>( statics[i].y() ) );
	// The title bar has no scroll bar: its deco frame (rects 11, 12) is empty.
	for ( int i : { 11, 12 } )
		if ( i < rectCount )
			rects[i].showGUIWindow( false );

	// The stockpile shares the instruction line, above the right panel.
	// Hidden foot infantry stays in the saved stockpile but is left out of the line.
	mc2::rules::VehicleStockpile stock;
	for ( const auto& [name, n] : LogisticsData::instance->vehicleStockpile().held )
		if ( !LogisticsData::instance->footHidden( LogisticsData::instance->getVariant( name.c_str() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr) ) )
			stock.add( name, n );
	if ( stock.total() > 0 )
	{
		std::string line = "VEHICLE STOCKPILE: " + std::to_string( stock.total() );
		int shown = 0;
		for ( const auto& [name, n] : stock.held )
		{
			if ( shown++ >= 3 ) { line += ", ...)"; break; }
			line += (shown == 1 ? " (" : ", ") + name + " x" + std::to_string( n );
			if ( shown == static_cast<int>(stock.held.size()) ) line += ")";
		}
		stockText = *SalvageListItem::variantNameText;
		stockText.moveTo( 373, 75 );
		stockText.resize( 391, 16 );
		stockText.setText( line );
	}

	BattleMech** pSortedMechs = static_cast<BattleMech**>(MC2_STACK_ALLOC( ObjectManager->numMechs * sizeof( BattleMech* ) ));
	int count = 0;
	for ( int i = 0; i < ObjectManager->numMechs; ++i )
	{
		BattleMech* pMech = ObjectManager->getMech( i );
		if (!pMech || !pMech->getExists()) continue;
		// A foot unit on a mech chassis (MC2X/MCO elementals) is no salvage row either.
		if (pMech->moveLevel != 2 && !pMech->prizeWreck && mc2wreck::salvageable(pMech->isDisabled(), pMech->isDestroyed(), pMech->causeOfDeath, cheatSalvageAll())
			&& !LogisticsData::instance->footHidden( LogisticsData::instance->getVariant( pMech->variantName ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr) ))
			pSortedMechs[count++] = pMech;
	}

	qsort( pSortedMechs, count, sizeof ( BattleMech* ), sortMechs );
	int mechsNoRoom = 0;	// wrecks past the 128-row list: not offered, logged below

	for (int i = 0; i < count; i++ )
	{
		BattleMech* pMech = pSortedMechs[i];
		if (!pMech || !pMech->getExists()) continue;
		if (pMech->moveLevel != 2 && mc2wreck::salvageable(pMech->isDisabled(), pMech->isDestroyed(), pMech->causeOfDeath, cheatSalvageAll())) // don't put copters in the list
		{
			if ( !mc2::rules::salvageRowHasRoom( salvageListBox.GetItemCount(), MAX_LIST_ITEMS ) )
			{
				++mechsNoRoom;
				continue;
			}
			SalvageListItem* pItem = new SalvageListItem( pMech, true );
			if ( !mc2::rules::salvageRowInserted( salvageListBox.AddItem( pItem ) ) )
			{
				delete pItem;
				++mechsNoRoom;
				continue;
			}
			pItem->setParent( this );
		}

	}


	// Wrecked enemy vehicles: listed when SALVAGE EVERYTHING > VEHICLES is on. Each row must be ticked (and paid) before recovery.
	int vehiclesEligible = 0, vehiclesListed = 0, vehiclesNoRoom = 0;
	for ( int i = 0; i < ObjectManager->numVehicles; i++ )
	{
		GroundVehicle* pVehicle = ObjectManager->getVehicle( i );
		if ( !vehicleRowVariant( pVehicle ) )
			continue;
		++vehiclesEligible;
		if ( !mc2::rules::salvageRowHasRoom( salvageListBox.GetItemCount(), MAX_LIST_ITEMS ) )
		{
			++vehiclesNoRoom;	// list full: never build a row (each owns a force-group icon slot) that cannot join the list
			continue;
		}
		SalvageListItem* pItem = new SalvageListItem( pVehicle, false );
		if ( !mc2::rules::salvageRowInserted( salvageListBox.AddItem( pItem ) ) )
		{
			delete pItem;	// list full (128 rows): the row never joined the list, so free it and do not count it
			++vehiclesNoRoom;
			continue;
		}
		pItem->setParent( this );
		++vehiclesListed;
		if ( vehiclesListed <= 3 )
			mc2::fmt::print_out( "[SALVAGE_SCREEN] vehicle row {:d} variant={} icon={:d}\n", mc2::fmt::as_i32( vehiclesListed ), mc2::fmt::safe( pItem->getMech() ? pItem->getMech()->getName().c_str() : "(null)" ), mc2::fmt::as_i32( pItem->isVehicle() ? 1 : 0 ) );
	}
	mc2::fmt::print_out( "[SALVAGE_SCREEN] vehicles total={:d} eligible={:d} listed={:d} noRoom={:d} mechsNoRoom={:d} mods={} prefsMods={} purchaseVehicles={:d} iconSlots={:d}\n", mc2::fmt::as_i32( ObjectManager->numVehicles ), mc2::fmt::as_i32( vehiclesEligible ), mc2::fmt::as_i32( vehiclesListed ), mc2::fmt::as_i32( vehiclesNoRoom ), mc2::fmt::as_i32( mechsNoRoom ), mc2::fmt::safe( LogisticsData::instance->rules().mods.c_str() ), mc2::fmt::safe( prefs.gameRules.mods.c_str() ), mc2::fmt::as_i32( LogisticsData::instance->rules().purchaseVehicles ? 1 : 0 ), mc2::fmt::as_i32( ForceGroupIcon::slotsInUse() ) );

	selMechArea.init( file );
	for ( int i = 0; i < salvageListBox.GetItemCount(); ++i )
	{
		SalvageListItem* pItem = static_cast<SalvageListItem*>( salvageListBox.GetItem( i ) );
		if ( pItem && pItem->getMech() )
		{
			salvageListBox.SelectItem( i );
			break;
		}
	}
	exitAnim.initWithBlockName( file, "SalvageAreaDoneAnimation" );
	entryAnim.initWithBlockName( file, "SalvageAreaFadeInAnimation" );
	entryAnim.begin();
	beginFadeIn( 1.0 );
	
	
}

void SalvageMechScreen::render()
{
	long xOffset = 0;
	long yOffset = 0;
	if ( bDone )
	{
		xOffset = exitAnim.getXDelta();
		yOffset = exitAnim.getYDelta();
	}
	float sx = 1.f, sy = 1.f, ox = 0.f, oy = 0.f;
	aObject::getCanvasTransform( sx, sy, ox, oy );
	// Rows: tick boxes (aButton), row pictures and the weight/price texts all go through the bridge, as on the bay page.
	aObject::beginGuiBridge( sx, sy, ox, oy );
	// Keep the 11-unit secondary face legible on the smaller canvas.
	const float rowScale = std::clamp( 19.f / ( 11.f * sy ), 1.1f, 1.3f );
	aObject::beginTextBridge( sx, sy, rowScale, ox, oy );
	aButton::setGuiBridgeRender( true );
	salvageListBox.move( xOffset, yOffset );
	salvageListBox.render( );
	salvageListBox.move( -xOffset, -yOffset );
	if ( !stockText.text.empty() )
		stockText.render( xOffset, yOffset );
	aButton::setGuiBridgeRender( false );
	aObject::endTextBridge();
	aObject::endGuiBridge();

	aObject::beginGuiBridge( sx, sy, ox, oy );
	aObject::beginTextBridge( sx, sy, 1.1f, ox, oy );
	selMechArea.render(xOffset, yOffset);
	aObject::endTextBridge();
	aObject::endGuiBridge();
	// The loadout's scroll frame only where the loadout scrolls.
	if ( LOADOUT_SCROLL_RECT < rectCount )
		rects[LOADOUT_SCROLL_RECT].showGUIWindow( selMechArea.loadoutScrolls() );

	aButton::setGuiBridgeRender( true );	// DONE and the other page buttons draw in the readable letters
	// The money at the top has no usable box in the layout: draw it here, right-aligned in the black display.
	const std::string money = textObjects[RP_TEXTID].textString();
	const unsigned long moneyColor = textObjects[RP_TEXTID].getColor();
	textObjects[RP_TEXTID].setText( "" );
	aObject::beginTextBridge( sx, sy, 1.1f, ox, oy );
	LogisticsScreen::render(xOffset, yOffset);
	aObject::endTextBridge();
	textObjects[RP_TEXTID].setText( money );
	if ( !money.empty() )
		GuiRuntime::DrawUiText( ox + ( 650 + xOffset ) * sx, oy + ( 15 + yOffset ) * sy, 100 * sx, 16 * sy, money.c_str(), static_cast<unsigned int>( moneyColor ), std::max( 6, static_cast<int>( 16.f * sy + 0.5f ) ), 1, "Agency Regular" );
	aButton::setGuiBridgeRender( false );

	long chosenCost = 0;
	bool anyChecked = false;
	for ( int i = 0; i < salvageListBox.GetItemCount(); ++i )
	{
		SalvageListItem* item = static_cast<SalvageListItem*>( salvageListBox.GetItem( i ) );
		if ( !item || !item->getMech() )
			continue;
		if ( item->isChecked() )
		{
			anyChecked = true;
			chosenCost += item->price();
		}
	}
	const long moneyLeft = LogisticsData::instance->getCBills();
	// Said only after a refused click, or when the chosen cost is above the money (the balance is below zero): never just because
	// the cheapest row left is dearer than what is left.
	const bool shortfall = mc2::rules::salvageShortOnCash( moneyLeft, s_refusedClick ? std::numeric_limits<long>::max() : -1, cheatInfiniteMoney() );
	auto X = [&]( float v ) { return ox + ( v + xOffset ) * sx; };
	auto Y = [&]( float v ) { return oy + ( v + yOffset ) * sy; };
	char costBuf[64], leftBuf[64];
	mc2::fmt::to_buf( costBuf, "CHOSEN COST {} C-BILLS", groupedCBills( chosenCost ) );
	mc2::fmt::to_buf( leftBuf, "MONEY LEFT {}{}", groupedCBills( moneyLeft ), shortfall ? "" : " C-BILLS" );
	const int fs = std::max( 6, static_cast<int>( 14.f * sy + 0.5f ) );
	// Inside the black text area at the bottom left, on the line of the ALL THAT FITS button: the line above is the page's help text.
	const float lineY = Y( ALL_FITS_TOP + 4 );
	GuiRuntime::DrawUiText( X( 30 ), lineY, 155 * sx, 14 * sy, costBuf, 0xffc8e100, fs, 0, "Agency Regular" );
	GuiRuntime::DrawUiText( X( 187 ), lineY, ( shortfall ? 116 : 149 ) * sx, 14 * sy, leftBuf, shortfall ? 0xffd45440u : 0xffffffffu, fs, 0, "Agency Regular" );
	if ( shortfall )
		GuiRuntime::DrawUiText( X( 307 ), lineY, 95 * sx, 14 * sy, "NOT ENOUGH C-BILLS", 0xffd45440u, fs, 0, "Agency Regular" );

	// The same steel button as the pages around it, not a plain grey box.
	mc2::chrome::button( { X( ALL_FITS_LEFT ), Y( ALL_FITS_TOP ), ALL_FITS_WIDTH * sx, ALL_FITS_HEIGHT * sy }, { allFitsHover, false, false, false, false },
		anyChecked ? "CLEAR ALL" : "ALL THAT FITS", std::max( 8, static_cast<int>( 13.f * sy + 0.5f ) ) );

	// DONE: the button art carries the word in old pixel letters. Blank its display and put the word in the font of the other pages' buttons.
	GuiRuntime::DrawUiRect( X( DONE_LEFT ), Y( DONE_TOP ), DONE_WIDTH * sx, DONE_HEIGHT * sy, 0xff000000, true );
	GuiRuntime::DrawUiText( X( DONE_LEFT ), Y( DONE_TOP ), DONE_WIDTH * sx, DONE_HEIGHT * sy, "DONE", 0xff2f9fe8, std::max( 8, static_cast<int>( 16.f * sy + 0.5f ) ), 2, "Agency Regular" );

// this animation draw a big white square and looks like crap
//	if ( !entryAnim.isDone() )
//	{
//		unsigned long color = entryAnim.getColor();
//		GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
//		drawRect( rect, color );
//	}

	
}

int	SalvageMechScreen::handleMessage( unsigned long message, unsigned long who)
{
	if ( who == 101 )
	{
		bDone = true;
		{
			soundSystem->stopBettySample(); // don't want to carry droning on to next screen
			if ( LogisticsData::instance->skipPilotReview() )
			{
				beginFadeOut(.5);
			}

			else
			{
				exitAnim.begin();
				exitAnim.update();
				fadeTime = 0.0f;
				fadeInTime= 0.f;
			}
		return 1;
		}
	}

	return 0;

}

bool SalvageMechScreen::isDone()
{
	return bDone && ( exitAnim.isDone() || ( fadeTime > fadeOutTime ) );
}
void SalvageMechScreen::update()
{
	int amount = LogisticsData::instance->getCBills();
	long color = 0xff005392;

	if ( amount != oldCBillsAmount )
	{
		previousAmount = oldCBillsAmount - amount;
		curCount = .00001f;
		oldCBillsAmount = amount;
		if ( previousAmount < 0 )
			soundSystem->playDigitalSample( WINDOW_OPEN );
		else
			soundSystem->playDigitalSample( WINDOW_CLOSE );
	}
	if ( curCount && curCount + frameLength < countDownTime  )
	{
		curCount += frameLength;
		float curAmount = previousAmount - (curCount/countDownTime * previousAmount); 
		amount += curAmount;
	
		color = 0xffc8e100;
		if ( curAmount > 0 )
			color = 0xffd45440;
	}
	else
		curCount = 0;


	char cBillText[32];
	mc2::fmt::to_buf( cBillText, "{}", groupedCBills( amount ) );
	textObjects[RP_TEXTID].setText( cBillText );
	textObjects[RP_TEXTID].setColor( color );

	// Once Done has been pressed (bDone) the screen is exiting and its list items
	// are about to be torn down; do not iterate items[] (GetCheckedItem/isChecked)
	// during teardown -- that path reads freed checkButtons (use-after-free).
	if ( !bDone )
	{
		salvageListBox.update();
		const long mouseX = userInput->getMouseX();
		const long mouseY = userInput->getMouseY();
		allFitsHover = mouseX >= ALL_FITS_LEFT && mouseX < ALL_FITS_LEFT + ALL_FITS_WIDTH
			&& mouseY >= ALL_FITS_TOP && mouseY < ALL_FITS_TOP + ALL_FITS_HEIGHT;
		const bool clicked = allFitsHover && userInput->isLeftClick();
		const bool key = gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED || gos_GetKeyStatus( KEY_SPACE ) == KEY_RELEASED;
		if ( clicked || key )
			toggleAllThatFits();
	}
	else
		allFitsHover = false;

	for ( int i = 0; i < buttonCount; i++ )
	{
		buttons[i].update();
/*		if ( buttons[i].pointInside( userInput->getMouseX(), userInput->getMouseY() )
			&& userInput->isLeftClick() )
		{
			handleMessage( aMSG_DONE, aMSG_DONE );
		}*/

	}

	entryAnim.update();
	exitAnim.update();

	selMechArea.update();

	LogisticsScreen::update();

	if ( exitAnim.isAnimating() )
		fadeTime = 0.f;
	
}

void SalvageMechScreen::toggleAllThatFits()
{
	std::vector<long> prices;
	std::vector<bool> selectable;
	bool anyChecked = false;
	for ( int i = 0; i < salvageListBox.GetItemCount(); ++i )
	{
		SalvageListItem* item = static_cast<SalvageListItem*>( salvageListBox.GetItem( i ) );
		const bool valid = item && item->canTick();
		prices.push_back( valid ? item->price() : 0 );
		selectable.push_back( valid );
		if ( item && item->isChecked() )
			anyChecked = true;
	}
	if ( anyChecked )
	{
		for ( int i = 0; i < salvageListBox.GetItemCount(); ++i )
		{
			SalvageListItem* item = static_cast<SalvageListItem*>( salvageListBox.GetItem( i ) );
			if ( item && item->isChecked() )
				item->setTicked( false );
		}
	}
	else
	{
		const std::vector<bool> chosen = mc2::rules::salvageAllThatFits( prices, selectable, LogisticsData::instance->getCBills(), cheatInfiniteMoney() );
		for ( int i = 0; i < salvageListBox.GetItemCount(); ++i )
			if ( chosen[static_cast<std::size_t>( i )] )
				static_cast<SalvageListItem*>( salvageListBox.GetItem( i ) )->setTicked( true );
	}
	soundSystem->playDigitalSample( LOG_SELECT );
}

void SalvageMechScreen::updateSalvage()
{
	for ( int i = 0; i < salvageListBox.GetItemCount(); i++ )
	{
		SalvageListItem* item = static_cast<SalvageListItem*>(salvageListBox.GetItem( i ));
		if ( !item || !item->getMech() ) continue;
		// Only a ticked row is received, once; settlement stocks nothing (logisticsdata_save.cpp setMissionCompleted).
		switch ( mc2::rules::salvageRowReceipt( item->isChecked(), item->isVehicle(), LogisticsData::instance->rules().purchaseVehicles ) )
		{
			case mc2::rules::SalvageReceipt::Stockpile: LogisticsData::instance->stockVehicle( item->getMech() ); break;
			case mc2::rules::SalvageReceipt::Inventory: LogisticsData::instance->addMechToInventory( item->getMech(), static_cast<LogisticsPilot*>(nullptr), 0 ); break;
			case mc2::rules::SalvageReceipt::None: break;
		}
	}
	mc2::fmt::print_out( "[SALVAGE_SCREEN] done vehicleInventory={:d} stockpile={:d}\n", mc2::fmt::as_i32( LogisticsData::instance->vehiclesInInventory() ), mc2::fmt::as_i32( LogisticsData::instance->vehicleStockpile().total() ) );
}


//////////////////////////////////////////////

SalvageListItem::~SalvageListItem()
{
	if ( SalvageMechArea::instance )
		SalvageMechArea::instance->forgetIcon( icon );	// the viewer panel only borrows the row's icon
	delete icon;	// returns its slot to the fixed 240-slot icon pool
	icon = nullptr;
	removeAllChildren( true );  // frees checkButton (it is a child)
	checkButton = nullptr;         // don't leave a dangling member behind
}

void	SalvageListItem::init( FitIniFile* file )
{
	if ( templateCheckButton )
		return;  // already initialized

	templateCheckButton = std::make_unique_for_overwrite<aAnimButton>();
	mechNameText = std::make_unique_for_overwrite<aText>();
	variantNameText = std::make_unique_for_overwrite<aText>();
	weightText = std::make_unique_for_overwrite<aText>();
	costText = std::make_unique_for_overwrite<aText>();
	cBillsIcon = std::make_unique_for_overwrite<aObject>();
	weightIcon = std::make_unique_for_overwrite<aObject>();

	templateCheckButton->init( *file, "SalvageAreaCheckBoxButton" );
	cBillsIcon->init( file, "CBillsIcon" );
	weightIcon->init( file, "WeightIcon" );
	mechNameText->init( file, "MechNameText" );
	variantNameText->init( file, "VariantNameText" );
	costText->init( file, "CBillsText" );
	weightText->init( file, "WeightText" );
	const long nameRight = costText->globalX() - NUMBER_WIDTH - 4;
	mechNameText->resize( nameRight - mechNameText->globalX(), 19 );
	variantNameText->move( 0, 2 );
	variantNameText->resize( nameRight - variantNameText->globalX(), 16 );

	file->seekBlock( "SalvageAreaMechEntryBox" );
	file->readIdLong( "XLocation", rect.left );
	file->readIdLong( "YLocation", rect.top );
	long width, height;
	file->readIdLong( "Width", width );
	file->readIdLong( "Height", height );
	templateCheckButton->resize( static_cast<long>( templateCheckButton->width() ), height );

	rect.right = rect.left + width;
	rect.bottom = rect.top + height;

	s_normalAnim = std::make_unique_for_overwrite<aAnimation>();
	s_pressedAnim = std::make_unique_for_overwrite<aAnimation>();
	s_highlightAnim = std::make_unique_for_overwrite<aAnimation>();


	
	s_normalAnim->init( file, "Normal" );
	s_pressedAnim->init( file, "Pressed" );
	s_highlightAnim->init( file, "Highlight" );


	file->seekBlock( "MechEntryIcon" );
	file->readIdLong( "XLocation", iconRect.left );
	file->readIdLong( "YLocation", iconRect.top );
	file->readIdLong( "Width", width );
	file->readIdLong( "Height", height );
	iconRect.right= iconRect.left + width;
	iconRect.bottom = iconRect.top + height;

		
}

SalvageListItem::SalvageListItem( Mover* pMech, bool isMechUnit )
{
	gosASSERT( pMech );

	checkButton = nullptr;  // ensure valid even on early-return (null pVariant) path

	const long width = rect.right - rect.left + static_cast<long>( templateCheckButton->width() ) + 3;
	aObject::init( 0, 2, width, rect.bottom - rect.top );
	setColor( 0 ); // The page supplies the black background. Leave the list border visible.

	pVariant = isMechUnit
		? LogisticsData::instance->getVariant( static_cast<BattleMech*>(pMech)->variantName ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr)
		: LogisticsData::instance->vehicleVariantByFitID( pMech->getTypeHandle() );
	isVehicleUnit = pVariant && pVariant->getChassis() && pVariant->getChassis()->isVehicle();
	// A ground vehicle draws its own force-group icon, never a mech silhouette; a helicopter is a mech object and draws as the mission draws it (MechIcon).
	icon = ( isVehicleUnit && !isMechUnit ? std::unique_ptr<ForceGroupIcon>( std::make_unique<VehicleIcon>() ) : std::unique_ptr<ForceGroupIcon>( std::make_unique<MechIcon>() ) ).release();
	icon->init( pMech );
	icon->update();

	// A salvageable mech may have a null/partial appearance (stub-substituted
	// chassis, partial GLB import â€” see "mech appearance has no base shape" warns).
	// Guard before deref so the salvage list survives it instead of crashing
	// (SalvageMechScreen::init, salvagemecharea.cpp).
	psRed = psGreen = psBlue = 0;
	Mech3DAppearance* salvAppr = isMechUnit ? static_cast<Mech3DAppearance*>(pMech->getAppearance()) : nullptr;
	if ( salvAppr )
		salvAppr->getPaintScheme( psRed, psGreen, psBlue );

	normalAnim = *s_normalAnim;
	pressedAnim = *s_pressedAnim;
	highlightAnim = *s_highlightAnim;

	if ( !pVariant )
	{
		state = DISABLED;
		const char* chassis = pMech->getName();
		aText* pText = new aText();
		*pText = *mechNameText;
		pText->setText( chassis && chassis[0] ? chassis : "UNKNOWN CHASSIS" );
		addChild( pText );
		pText = new aText();
		*pText = *variantNameText;
		pText->setText( "Unknown variant" );
		addChild( pText );
		return;
	}

	// The shown price is the charged price (whole C-Bills); a vehicle bound for the stockpile costs nothing.
	costToSalvage = mc2::rules::salvagePriceFactor( mc2::rules::current().salvage ) * static_cast<float>(pVariant->getCost());
	costToSalvage = static_cast<float>( mc2::rules::salvageRowPrice( isVehicleUnit, LogisticsData::instance->rules().purchaseVehicles,
		static_cast<long>( costToSalvage ) ) );


	// add the chassis
	aText* pText = new aText();
	*pText = *mechNameText;
	pText->setText( pVariant->getChassisDisplayName().c_str() );
	addChild( pText );

	// add the variant name
	pText = new aText( );
	*pText = *variantNameText;
	pText->setText( pVariant->getName() );
	addChild( pText );


	// add salvage
	char text[64];
	long salvageAmount = costToSalvage;
	mc2::fmt::to_buf( text, "{}", groupedCBills( salvageAmount ) );
 	pText = new aText(  );
	*pText = *costText;
	pText->setText( text );
	giveNumberBox( pText, 3 );	// the price text sits 3 units above the middle of its icon
	addChild( pText );

	// add tonnage
	// Whole tons, rounded as the panel rounds them (tonsText).
	const float tonnage = isMechUnit ? static_cast<float>( static_cast<BattleMech*>(pMech)->tonnage ) : pVariant->getMaxWeight();
	mc2::fmt::to_buf( text, "{}", mc2::rules::tonsText( tonnage ) );
	pText = new aText(  );
	*pText = *weightText;
	pText->setText( text );
	giveNumberBox( pText, -1 );
	addChild( pText );

	// need to make the check box button
	aAnimButton* pButton = new aAnimButton;
	*pButton = *templateCheckButton;
	pButton->setID( CHECK_BUTTON );
	addChild( pButton );
	checkButton = pButton;
	pButton->press( false );

	// add the icons
	aObject* pObject = new aObject;
	*pObject = *cBillsIcon;
	addChild( pObject );

	pObject = new aObject;
	*pObject = *weightIcon;
	addChild( pObject );

	normalAnim.begin();

	
}

void SalvageListItem::update()
{
	// Item never finished construction (null pVariant -> ctor early return):
	// checkButton is NULL. Skip rather than deref it below.
	if ( !checkButton )
		return;

	long mouseX = userInput->getMouseX();
	long mouseY = userInput->getMouseY();

	if ( !cheatInfiniteMoney() && costToSalvage > LogisticsData::instance->getCBills()
		&& !isChecked() )
	{
		disable( );
		checkButton->disable( 1 );
		if ( pointInside( mouseX, mouseY ) && showWindow == true )
		{
			if ( userInput->isLeftClick() )
			{
				SalvageMechArea::instance->setMech( pVariant, psRed, psGreen, psBlue, isVehicleUnit ? icon : nullptr );
				s_refusedClick = true;
				soundSystem->playDigitalSample( LOG_WRONGBUTTON );
			}
		}
	}
	else if ( !isChecked() && getState() == DISABLED )
	{
		setState( ENABLED );
		checkButton->disable( 0 );
		if ( pointInside( mouseX, mouseY ) && showWindow == true )
		{
			if ( userInput->isLeftClick() )
			{
				SalvageMechArea::instance->setMech( pVariant, psRed, psGreen, psBlue, isVehicleUnit ? icon : nullptr );	
			}
		}
	}

	else
	{

		if ( pointInside( mouseX, mouseY ) && showWindow == true )
		{
			if ( userInput->isLeftClick() )
			{
				SalvageMechArea::instance->setMech( pVariant, psRed, psGreen, psBlue, isVehicleUnit ? icon : nullptr );	
				pressedAnim.begin();
			}
			// here's where you'd do the highlight thing
			else
			{
				if ( state != aListItem::HIGHLITE )
				{
					highlightAnim.begin();
				}
				else
				{
					if ( !highlightAnim.isAnimating() )
						highlightAnim.begin();
					highlightAnim.update();
				}
			}
		}
		if ( state == aListItem::SELECTED )
		{
			if ( !pressedAnim.isAnimating() )
			{
				pressedAnim.begin();
				SalvageMechArea::instance->setMech( pVariant, psRed, psGreen, psBlue, isVehicleUnit ? icon : nullptr );
			}
			pressedAnim.update();
		}
	}

	normalAnim.update();

	aObject::update();
}

void SalvageListItem::render()
{
	aObject::render();
	// The small picture sits inside the row, centred in its column: the old art ran past the row's lower line.
	const float rowH = location[2].y - location[0].y;
	const float side = std::max( 8.f, std::min( rowH - 6.f, static_cast<float>( iconRect.right - iconRect.left ) ) );
	const float picL = location[0].x + iconRect.left + ( static_cast<float>( iconRect.right - iconRect.left ) - side ) * .5f;
	const float picT = location[0].y + ( rowH - side ) * .5f;
	drawUnitIcon( icon, picL, picT, picL + side, picT + side );

	long color = state == HIGHLITE ? highlightAnim.getColor() : normalAnim.getColor();
	if ( state == SELECTED )
		color = pressedAnim.getColor();

	if ( state == DISABLED )
		color = pVariant ? 0xff888888 : 0xffb8b8b8;

	for ( int i = 0; i < this->pNumberOfChildren; i++ )
	{
		pChildren[i]->setColor( color, 1 );
	}
	// The weight and price icons are art, not text: full colour on every row (they were dim on all rows but the picked one).
	if ( pVariant && state != DISABLED && pNumberOfChildren >= 2 )
	{
		pChildren[pNumberOfChildren - 1]->setColor( 0xffffffff, 1 );
		pChildren[pNumberOfChildren - 2]->setColor( 0xffffffff, 1 );
	}
		
	GUI_RECT tmp;
	tmp.right = globalRight();
	tmp.left = tmp.right - ( rect.right - rect.left );
	tmp.top = location[0].y;
	tmp.bottom = location[2].y;
	drawEmptyRect( tmp, color, color );


}

bool SalvageListItem::isChecked()
{
	// Guard: checkButton may be NULL on the early-return ctor path (null pVariant).
	if ( !checkButton )
	{
		// Diagnostic (one-shot): GetCheckedItem reached a salvage item with no
		// checkButton. The !bDone gate in SalvageMechScreen::update should prevent
		// any post-teardown poll; if this fires, that gate has regressed and the
		// old use-after-free window is back -- make it loud instead of silent.
		static bool s_warned = false;
		if ( !s_warned )
		{
			s_warned = true;
			printf("[SALVAGE] WARN isChecked() on item with NULL checkButton "
			       "(stale post-Done poll? UAF guard tripped)\n");
			fflush(stdout);
		}
		return false;
	}
	return checkButton->isPressed();
}

void SalvageListItem::setTicked( bool on )
{
	if ( !checkButton || !pVariant || isChecked() == on )
		return;
	checkButton->disable( true );
	checkButton->disable( false );
	checkButton->press( on );
	if ( on && state == DISABLED )
		state = ENABLED;
	s_refusedClick = false;
	const long delta = mc2::rules::salvageRowBalanceDelta( cheatInfiniteMoney(), on, static_cast<long>( costToSalvage ) );
	if ( delta < 0 )
		LogisticsData::instance->decrementCBills( -delta );
	else if ( delta > 0 )
		LogisticsData::instance->addCBills( delta );
}

int SalvageListItem::handleMessage( unsigned long message, unsigned long who )
{
	if ( message == aMSG_LEFTMOUSEDOWN )
	{
		if ( who == CHECK_BUTTON )
		{
			s_refusedClick = false;
			const long delta = mc2::rules::salvageRowBalanceDelta( cheatInfiniteMoney(), checkButton->isPressed(), static_cast<long>(costToSalvage) );
			if ( delta < 0 )
				LogisticsData::instance->decrementCBills( -delta );
			else if ( delta > 0 )
				LogisticsData::instance->addCBills( delta );
			mc2::fmt::print_out( "[SALVAGE_SCREEN] {} variant={} vehicle={:d} price={:d} cbills={:d}\n", checkButton->isPressed() ? "ticked" : "unticked",
				mc2::fmt::safe( pVariant ? pVariant->getName().c_str() : "(null)" ), mc2::fmt::as_i32( isVehicleUnit ? 1 : 0 ), mc2::fmt::as_i32( static_cast<long>(costToSalvage) ),
				mc2::fmt::as_i32( LogisticsData::instance->getCBills() ) );
		}

		return 1;
	}
	return 0;
}

//////////////////////////////////


SalvageMechArea::SalvageMechArea()
{
	statics = nullptr;
	rects = nullptr;
	staticCount = rectCount = textCount = 0;
	textObjects = nullptr;
	gosASSERT( !instance );
	instance = this;
	unit = nullptr;
}

SalvageMechArea::~SalvageMechArea()
{
	instance = nullptr;	
}

void SalvageMechArea::init( FitIniFile* file )
{
	file->seekBlock( "SalvageAreaRect8" );
	long left, right, top, bottom;
	file->readIdLong( "left", left );
	file->readIdLong( "top", top );
	file->readIdLong( "right", right );
	file->readIdLong( "top", top );
	file->readIdLong( "bottom", bottom );
	loadoutListBox.init( left, top + 4, right - left, bottom - top - 4 );	// the first line clear of the frame's top line
	loadoutListBox.hideIdleScrollBar( true );	// no empty scroll frame when the loadout fits

	file->seekBlock( "SalvageAreaRect6" );
	file->readIdLong( "left", left );
	file->readIdLong( "top", top );
	file->readIdLong( "right", right );
	file->readIdLong( "top", top );
	file->readIdLong( "bottom", bottom );
	mechCamera.init( left, top, right, bottom );



	LogisticsScreen::init(*file, nullptr, "SalvageAreaMechText", nullptr, nullptr );
	textObjects[NAME_TEXTID].resize( 391, 20 );
	char blockName[64];
	for ( int i = 0; i < 3; i++ )
	{
		mc2::fmt::to_buf( blockName, "AttributeMeter{:d}", mc2::fmt::as_i32(i) );
		attributeMeters[i].init( file, blockName );
	}

	// The weight text takes the range text's font, and each value text is centred on the middle of its icon (the icons' rows
	// are 39 apart from y = 125). The legacy layout puts them at the top of their boxes.
	textObjects[WEIGHT_TEXTID].font = textObjects[RANGE_TEXTID].font;
	const long iconRowTop[] = { 125, 203, 242, 281, 164 };
	const int valueText[] = { WEIGHT_TEXTID, ARMOR_TEXTID, SPEED_TEXTID, JUMP_TEXTID, RANGE_TEXTID };
	for ( int i = 0; i < 5; i++ )
	{
		aText& t = textObjects[valueText[i]];
		t.moveTo( static_cast<long>( t.x() ), iconRowTop[i] + 16 - 8 );
		t.resize( 760 - t.globalX(), 16 );
		if ( valueText[i] == ARMOR_TEXTID || valueText[i] == SPEED_TEXTID || valueText[i] == JUMP_TEXTID )
			t.alignment = 1;
	}
}

void SalvageMechArea::update()
{
	loadoutListBox.update();
	mechCamera.update();
}
void SalvageMechArea::setMech( LogisticsVariant* pMech, long red, long green, long blue, ForceGroupIcon* vehicleIcon )
{
	// Two wrecks of one variant can differ in paint scheme or icon: the same variant alone is not the same selection.
	if ( pMech == unit && red == paintRed && green == paintGreen && blue == paintBlue && vehicleIcon == unitIcon )
		return;
	paintRed = red;
	paintGreen = green;
	paintBlue = blue;
	loadoutListBox.setMech( pMech );
	const long textRight = loadoutListBox.globalRight() - loadoutListBox.getScrollBarWidth() - 6;
	for ( int i = 0; i < loadoutListBox.GetItemCount(); ++i )
	{
		auto* row = loadoutListBox.GetItem( i );
		row->resize( textRight - row->globalX(), static_cast<long>( row->height() ) );
		row->setColor( salvageRangeColor( row->getColor() ) );
	}
	unitIcon = vehicleIcon;
	if ( pMech )
	{
		// Vehicles and infantry never load into the mech viewer: their icon is drawn in its place.
		if ( vehicleIcon )
			mechCamera.setMech( nullptr );
		else
		{
			mechCamera.setMech( mc2::str::file_stem( pMech->getFileName() ).c_str(), blue, red, green );
			if ( mechCamera.hasObject() )
			{
				// The shop's fit-to-panel framing, two thirds of the box: any chassis, a tall 100-tonner too, fills the same share.
				mechCamera.setScale( pMech->getChassis()->getScale() );
				mechCamera.setFramedPose( 0.67f, -35.f, 15.f );
			}
		}

		textObjects[NAME_TEXTID].setText( pMech->getName() );
		char text[256];
		mc2::fmt::to_buf( text, "{} tons", mc2::rules::tonsText( pMech->getMaxWeight() ) );
		textObjects[WEIGHT_TEXTID].setText( text );
		mc2::fmt::to_buf( text, "{:d}", mc2::fmt::as_i32(pMech->getArmor()) );
		textObjects[ARMOR_TEXTID].setText( text );
		mc2::fmt::to_buf( text, "{:d}", mc2::fmt::as_i32(pMech->getDisplaySpeed().value_or(-1)) );
		textObjects[SPEED_TEXTID].setText( text );
		mc2::fmt::to_buf( text, "{:d}", mc2::fmt::as_i32(pMech->getJumpRange() * 25) );
		textObjects[JUMP_TEXTID].setText( text );
		uint32_t tmpColor{};
		textObjects[RANGE_TEXTID].setText( pMech->getOptimalRangeString( tmpColor ) );
		textObjects[RANGE_TEXTID].setColor( salvageRangeColor( tmpColor ) );

		attributeMeters[0].setValue( (static_cast<float>(pMech->getArmor()))/MAX_ARMOR_RANGE );
		attributeMeters[1].setValue( (static_cast<float>(pMech->getSpeed()))/MAX_SPEED_RANGE );
		attributeMeters[2].setValue( (static_cast<float>(pMech->getJumpRange()) * 25.0f)/MAX_JUMP_RANGE );

	}
	else
	{
		textObjects[WEIGHT_TEXTID].setText( "" );
		textObjects[ARMOR_TEXTID].setText( "" );
		textObjects[SPEED_TEXTID].setText( "" );
		textObjects[JUMP_TEXTID].setText( "" );
		attributeMeters[0].setValue( 0 );
		attributeMeters[1].setValue( 0 );
		attributeMeters[2].setValue( 0 );
		mechCamera.setMech( nullptr );

	}

	unit = pMech;

}



void SalvageMechArea::render(long xOffset, long yOffset)
{
	loadoutListBox.move( xOffset, yOffset );
	loadoutListBox.render();
	loadoutListBox.move( -xOffset, -yOffset );
	
	if ( this->unit )
	{
		for ( int i = 0; i < textCount; i++ )
		{
			textObjects[i].move( xOffset, yOffset );
			textObjects[i].render();
			textObjects[i].move( -xOffset, -yOffset );

		}

		for (auto & attributeMeter : attributeMeters)
		{
			attributeMeter.render(xOffset, yOffset);
		}

		if ( unitIcon )
		{
			// Fit the unit icon as a centred square in the viewer panel.
			const float w = mechCamera.bounds[2] - mechCamera.bounds[0], h = mechCamera.bounds[3] - mechCamera.bounds[1];
			const float side = w < h ? w : h;
			const float l = mechCamera.bounds[0] + (w - side) * .5f + xOffset, t = mechCamera.bounds[1] + (h - side) * .5f + yOffset;
			drawUnitIcon( unitIcon, l, t, l + side, t + side );
		}
		else if ( !xOffset && !yOffset )
		{
			// PREVIEW-FBO-FIXED-800x600-1: composite via real-resolution ratio.
			// UI-ASPECT-ANCHOR-1: canvas-aware composite transform (see aObject).
			float sx = 1.f, sy = 1.f, cox = 0.f, coy = 0.f;
			aObject::getCanvasTransform( sx, sy, cox, coy );
			mechCamera.setPreviewOffscreen( true );
			mechCamera.render();
			mechCamera.drawPreviewToPanel(
				mechCamera.bounds[0] * sx + cox, mechCamera.bounds[1] * sy + coy,
				(mechCamera.bounds[2] - mechCamera.bounds[0]) * sx,
				(mechCamera.bounds[3] - mechCamera.bounds[1]) * sy );
		}
	}


}



//*************************************************************************************************
// end of file ( SalvageMechArea.cpp )
