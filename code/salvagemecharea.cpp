#include <memory>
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

	// Vehicle stockpile line under the list: salvaged vehicles and infantry are kept here, not in the mech bay.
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
		stockText.moveTo( left, bottom + 4 );
		stockText.resize( right - left, 16 );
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
	salvageListBox.SelectItem( 0 );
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
	salvageListBox.move( xOffset, yOffset );
	salvageListBox.render( );
	salvageListBox.move( -xOffset, -yOffset );
	if ( !stockText.text.empty() )
		stockText.render( xOffset, yOffset );
	
	selMechArea.render(xOffset, yOffset);
	

	
	LogisticsScreen::render(xOffset, yOffset);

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
			color = 0xffa21600;
	}
	else
		curCount = 0;


	char cBillText[32];
	mc2::fmt::to_buf( cBillText, "{:d}", mc2::fmt::as_i32(amount) );
	textObjects[RP_TEXTID].setText( cBillText );
	textObjects[RP_TEXTID].setColor( color );

	// Once Done has been pressed (bDone) the screen is exiting and its list items
	// are about to be torn down; do not iterate items[] (GetCheckedItem/isChecked)
	// during teardown -- that path reads freed checkButtons (use-after-free).
	if ( !bDone )
		salvageListBox.update();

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

	file->seekBlock( "SalvageAreaMechEntryBox" );
	file->readIdLong( "XLocation", rect.left );
	file->readIdLong( "YLocation", rect.top );
	long width, height;
	file->readIdLong( "Width", width );
	file->readIdLong( "Height", height );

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

	long width = rect.right - rect.left;
	aObject::init( 0, 2, width, rect.bottom - rect.top );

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
		return;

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
	mc2::fmt::to_buf( text, "{:d}", mc2::fmt::as_i32(salvageAmount) );
 	pText = new aText(  );
	*pText = *costText;
	pText->setText( text );
	addChild( pText );

	// add tonnage
	// Whole tons, rounded as the panel rounds them (tonsText).
	const float tonnage = isMechUnit ? static_cast<float>( static_cast<BattleMech*>(pMech)->tonnage ) : pVariant->getMaxWeight();
	mc2::fmt::to_buf( text, "{}", mc2::rules::tonsText( tonnage ) );
	pText = new aText(  );
	*pText = *weightText;
	pText->setText( text );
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
	icon->renderUnitIcon( iconRect.left + location[0].x + 3, iconRect.top + location[0].y + 5, 
		iconRect.right + location[0].x, iconRect.bottom + location[0].y );

	long color = state == HIGHLITE ? highlightAnim.getColor() : normalAnim.getColor();
	if ( state == SELECTED )
		color = pressedAnim.getColor();

	if ( state == DISABLED )
		color = 0xff373737;

	for ( int i = 0; i < this->pNumberOfChildren; i++ )
	{
		pChildren[i]->setColor( color, 1 );
	}
		
	GUI_RECT tmp;
	tmp.left = location[0].x + templateCheckButton->width() + 3;
	tmp.right = tmp.left + rect.right - rect.left;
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

int SalvageListItem::handleMessage( unsigned long message, unsigned long who )
{
	if ( message == aMSG_LEFTMOUSEDOWN )
	{
		if ( who == CHECK_BUTTON )
		{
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
	loadoutListBox.init( left, top, right - left, bottom - top );

	file->seekBlock( "SalvageAreaRect6" );
	file->readIdLong( "left", left );
	file->readIdLong( "top", top );
	file->readIdLong( "right", right );
	file->readIdLong( "top", top );
	file->readIdLong( "bottom", bottom );
	mechCamera.init( left, top, right, bottom );



	LogisticsScreen::init(*file, nullptr, "SalvageAreaMechText", nullptr, nullptr );

	char blockName[64];
	for ( int i = 0; i < 3; i++ )
	{
		mc2::fmt::to_buf( blockName, "AttributeMeter{:d}", mc2::fmt::as_i32(i) );
		attributeMeters[i].init( file, blockName );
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
	unitIcon = vehicleIcon;
	if ( pMech )
	{
		// Vehicles and infantry never load into the mech viewer: their icon is drawn in its place.
		if ( vehicleIcon )
			mechCamera.setMech( nullptr );
		else
			mechCamera.setMech( mc2::str::file_stem( pMech->getFileName() ).c_str(), blue, red, green );

		textObjects[NAME_TEXTID].setText( pMech->getName() );
		char text[256];
		mc2::fmt::to_buf( text, "{}", mc2::rules::tonsText( pMech->getMaxWeight() ) );
		textObjects[WEIGHT_TEXTID].setText( text );
		mc2::fmt::to_buf( text, "{:d}", mc2::fmt::as_i32(pMech->getArmor()) );
		textObjects[ARMOR_TEXTID].setText( text );
		mc2::fmt::to_buf( text, "{:d}", mc2::fmt::as_i32(pMech->getDisplaySpeed().value_or(-1)) );
		textObjects[SPEED_TEXTID].setText( text );
		mc2::fmt::to_buf( text, "{:d}", mc2::fmt::as_i32(pMech->getJumpRange() * 25) );
		textObjects[JUMP_TEXTID].setText( text );
		uint32_t tmpColor{};
		textObjects[RANGE_TEXTID].setText( pMech->getOptimalRangeString( tmpColor ) );
		textObjects[RANGE_TEXTID].setColor( ( tmpColor ) );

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
			unitIcon->renderUnitIcon( l, t, l + side, t + side );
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
