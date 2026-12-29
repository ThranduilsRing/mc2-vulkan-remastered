#include "Platform/Input.hpp"
#include "game_rules.h"
#define MECHPURCHASESCREEN_CPP
/*************************************************************************************************\
MechPurchaseScreen.cpp			: Implementation of the MechPurchaseScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"mechpurchasescreen.h"
#include "Gates/gate.h"
#include"mclib.h"
#include"logisticsdata.h"
#include"mechbayscreen.h"
#include"gamesound.h"
#include "../res/strings.res.h"
#include"simplecamera.h"
#include"attributemeter.h"
#include"chatwindow.h"
#include"multplyr.h"
#include"../GuiRuntime/GuiRuntime.h"
#include "mc2fmt.h"
#include "resource_messages.h"
#include "campaign_shell.h"
#include "imgui.h"
#include "../GameOS/gameos/ui_texture.h"
#include "../mclib/texture_assets.h"
#include "../GameOS/gameos/gos_input.h"

MechPurchaseScreen* MechPurchaseScreen::s_instance = nullptr;

// Interactive cheat gate
// The launcher writes these into launcher_env.json, which main() applies after static initialization, so they
// are read at first use rather than in a namespace-scope initializer.
static bool cheatInfiniteMoney() { const bool on = mc2::rules::campaignToggle("@infinite-money", mc2::gate::get<"MC2_CHEAT_INFINITE_MONEY">()); return on; }

constexpr int INVENTORY_ID = 88;


//-------------------------------------------------------------------------------------------------

MechPurchaseScreen::MechPurchaseScreen(  ) 
: inventoryListBox( 1, 0 )
{
	status = RUNNING;
	gosASSERT( !s_instance );
	s_instance = this;
	acceptPressed = 0;
	pDragMech = nullptr;
	dragStartLeft = 0;
	helpTextArrayID = 4; 
	defsHelpTextKey = "game.mcl_mdollar.text.help_text";
	inventoryListBox.setID( INVENTORY_ID );

	countDownTime = .5;
	curCount = 0.0;
	previousAmount = 0;

	oldCBillsAmount  =0;

	flashTime = 0.f;
}

//-------------------------------------------------------------------------------------------------

MechPurchaseScreen::~MechPurchaseScreen()
{
	s_instance = nullptr;

	inventoryListBox.destroy();
}


//-------------------------------------------------------------------------------------------------

int MechPurchaseScreen::init( FitIniFile& file )
{
	MechListBox::init();

	mechDisplay.init();

	setLayoutNeeds( { "mcl_m$.fit", 39, 4, 5, 0, 5, false } ); // stock element counts; see LayoutNeeds
	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button" );

	(static_cast<aObject*>(&inventoryListBox))->init( rects[0].left(), rects[0].top(),
		rects[0].width(), rects[0].height() );

	inventoryListBox.setScrollBarOrange();



	for ( int i= 0; i < buttonCount; i++ )
		buttons[i].setMessageOnRelease();


	return NO_ERR;
}
//-------------------------------------------------------------------------------------------------

void MechPurchaseScreen::update()
{

	
	if ( !MPlayer || !ChatWindow::instance()->pointInside(userInput->getMouseX(), userInput->getMouseY()) )
		LogisticsScreen::update();
	

	// update CBills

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
	else if ( flashTime )
	{
		flashTime += frameLength;
		if ( flashTime < .125
			|| ( flashTime > .25 && flashTime < .3875 )
			|| ( flashTime > .5 && flashTime < .6625 ) )
		{
			color = 0xff000000;
		}
		else if ( flashTime > .75 )
		{
			flashTime = 0;
		}
		else
		{
			color = 0xffff0000;			
		}
	}
	

	char tmp[64];
	(*std::format_to_n( tmp, sizeof(tmp) - 1, "{:d} ", mc2::fmt::as_i32(amount)).out = '\0');
	textObjects[1].setText( tmp );
	textObjects[1].setColor( color );
	// CBILLS-MIRROR-1: the defs page suppresses the legacy readout — mirror the
	// live amount into the defs text element (same pattern as mechbayscreen's
	// cbills_text). Without this the panel showed the static fit label
	// ("C-Bills") instead of the number.
	setDefsElementText( "game.mcl_mdollar.text.cbills", tmp );

	int oldSell = inventoryListBox.GetSelectedItem();
	inventoryListBox.update();
	int newSell = inventoryListBox.GetSelectedItem();
	if ( oldSell != newSell && newSell != -1 )
	{
		purchaseSelection = nullptr;
	}

	LogisticsMech* pCurSell = inventoryListBox.getCurrentMech();
	LogisticsMech* pCurBuy = purchaseSelection;

	// disable the sell button
	buttons[2].disable( pCurSell ? 0 : 1);

	if ( pCurBuy && !cheatInfiniteMoney() && pCurBuy->getCost() > LogisticsData::instance->getCBills() )
		pCurBuy = nullptr;

	// Detail comparison reference: the selected storage 'Mech, else the heaviest owned one.
	const auto inventory = LogisticsData::instance->getInventory();
	const int heaviest = mc2::logistics_ui::heaviestOwnedIndex( static_cast<int>( inventory.size() ),
		[&]( int i ) { return inventory[static_cast<std::size_t>( i )]->getMaxWeight(); } );
	const LogisticsMech* pReference = pCurSell;
	if ( !pReference && heaviest >= 0 )
		pReference = inventory[static_cast<std::size_t>( heaviest )];
	mechDisplay.setReferenceMech( pReference );

	LogisticsMech* pShown = purchaseSelection ? purchaseSelection : pCurSell;
	if ( pShown )
		setMech( pShown );

	buttons[1].disable( pCurBuy ? 0 : 1 );
	std::string buyReason;
	if ( !pCurBuy && purchaseSelection && !cheatInfiniteMoney()
		&& purchaseSelection->getCost() > LogisticsData::instance->getCBills() )
		buyReason = mc2msg::message<IDS_DISABLED_MISSING_CBILLS>(
			static_cast<long>( purchaseSelection->getCost() - LogisticsData::instance->getCBills() ) );
	setDefsElementHelpReason( "game.mcl_mdollar.button.buy_button", buyReason );

	// The help line says the selected unit's price and the money left; hovered control help keeps its text.
	const bool hoverHelpShown = defsHelpHovered || !textObjects[helpTextArrayID].textString().empty();
	if ( !hoverHelpShown )
	{
		const std::string helpLine = pShown
			? mc2::logistics_ui::shopPriceHelpLine( pShown->getCost(), LogisticsData::instance->getCBills() )
			: std::string();
		const bool defsLine = !defsHelpTextKey.empty() && setDefsElementText( defsHelpTextKey, helpLine );
		if ( !defsHelpTextKey.empty() )
			setDefsElementVisible( defsHelpTextKey, !helpLine.empty() );
		textObjects[helpTextArrayID].setText( defsLine ? std::string() : helpLine );
	}
	else if ( !defsHelpTextKey.empty() )
		setDefsElementVisible( defsHelpTextKey, true );
	if ( !pCurBuy &&
		userInput->isLeftClick() && buttons[1].pointInside( userInput->getMouseX(), userInput->getMouseY() ) )
	{
		if ( !flashTime )
			flashTime = .0001f;
	}

	// drag and drop
	// update drag and drop
	if ( pDragMech )
	{
		dragIcon.moveTo( userInput->getMouseX() - dragIcon.width() / 2, 
			userInput->getMouseY() - dragIcon.height() / 2 );

		if ( userInput->leftMouseReleased(  ) )
		{
			endDrag();	
		}

	}

	mechDisplay.update();

	inventoryListBox.enableAllItems();

	if ( MPlayer && ChatWindow::instance() )
		ChatWindow::instance()->update();

}

//-------------------------------------------------------------------------------------------------

void MechPurchaseScreen::render( int xOffset, int yOffset )
{

	if ( !xOffset && !yOffset )
	{
		if ( !MPlayer && !LogisticsData::instance->isSingleMission() && LogisticsData::instance->newMechsAvailable() )
		{
			soundSystem->playBettySample( BETTY_NEW_MECHS );
			LogisticsData::instance->setNewMechsAcknowledged();
		}
	}

	// Legacy->display scale for the text bridge (crisp TTF labels on the two mech
	// lists + the mech-info display, matching the data/defs UI layer).
	// UI-ASPECT-ANCHOR-1: canvas-aware transform (scale + pad origin).
	float tbSx = 1.f, tbSy = 1.f, tbOx = 0.f, tbOy = 0.f;
	aObject::getCanvasTransform( tbSx, tbSy, tbOx, tbOy );

	// Only the two mech lists need the text bridge (mech names).  mechDisplay routes
	// its info text into the mcl_mechinfo defs page and its loadout into a defs GuiList
	// (matching Mech Bay), so it must NOT be bridged -- otherwise the legacy loadout
	// list would TTF-draw on top of the GuiList and double up.
	// DEFS-LIST-ICONS-1: full GUI bridge (not just text) so the MechListBoxItem
	// quads — mech silhouette icons, cost icons, row outlines, scrollbars — reach
	// the ImGui layer instead of being buried under the defs page (text-only
	// rows). aListBox::render also clips bridged edge rows to the box instead of
	// letting them spill below it (DEFS-LIST-CLIP-1).
	aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
	aObject::beginTextBridge( tbSx, tbSy, 1.0f, tbOx, tbOy );
	inventoryListBox.move( xOffset, yOffset);
	inventoryListBox.render();
	inventoryListBox.move( -xOffset, -yOffset );

	aObject::endTextBridge();
	aObject::endGuiBridge();

	mechDisplay.render( xOffset, yOffset );

	LogisticsScreen::render( xOffset, yOffset );
	renderPurchaseGroups(xOffset, yOffset);

	if ( pDragMech )
	{
		aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
		dragIcon.render();
		aObject::endGuiBridge();
	}

	
	if ( MPlayer && ChatWindow::instance() )
		ChatWindow::instance()->render(xOffset, yOffset);



}

//-------------------------------------------------------------------------------------------------

bool MechPurchaseScreen::matchesCategory( const LogisticsMech* pMech ) const
{
	return mc2purchase::matchesCategory( purchaseCategory, pMech->getVariant()->getChassis()->isVehicle(), pMech->getMaxWeight() );
}

// The storage list: one row per variant held (outside the force groups), restricted to the active category.
void MechPurchaseScreen::fillStorageList()
{
	inventoryListBox.removeAllItems(true);
	for ( auto& mechElem : LogisticsData::instance->getInventory() )
	{
		if ( mechElem->getForceGroup() || !matchesCategory( mechElem ) )
			continue;
		bool bFound = false;
		for ( int i = 0; i < inventoryListBox.GetItemCount(); i++ )
			if ( LogisticsMech* rowMech = (static_cast<MechListBoxItem*>(inventoryListBox.GetItem(i)))->getMech(); rowMech && rowMech->getVariant() == mechElem->getVariant() )
				bFound = true;
		if ( !bFound )
			inventoryListBox.AddItem( new MechListBoxItem( mechElem, 1 ) );
	}
}

void MechPurchaseScreen::begin()
{

	inventoryListBox.removeAllItems(true);
	purchaseSelection = nullptr;
	purchaseMechs.clear();
	// initialize both the inventory and icon lists
	auto mechList = LogisticsData::instance->getInventory();
	prevInventory.clear();

	LogisticsMech* pSelMech = nullptr;

	oldCBillsAmount = LogisticsData::instance->getCBills();
	openingCBills = LogisticsData::instance->getCBills();
	openingStock = LogisticsData::instance->extra.stock;


	for (auto & mechElem : mechList)
		if ( !mechElem->getForceGroup() )
			prevInventory.push_back( *mechElem );
	purchaseCategory = mc2purchase::Category::All;
	shopSort = {};
	mechDisplay.setReferenceMech( nullptr );
	fillStorageList();

	MechListBoxItem* item = static_cast<MechListBoxItem*>(inventoryListBox.GetItem( 0 ));
	if ( item )
	{
		inventoryListBox.SelectItem( 0 );
		pSelMech = item->getMech();
	}
	

	int count = 0;
	LogisticsData::instance->getPurchasableMechs(nullptr, count);
	std::vector<LogisticsVariant*> pVariants(count);
	LogisticsData::instance->getPurchasableMechs(pVariants.data(), count);
	std::vector<mc2purchase::Item> catalog;

	for ( int i =0; i < count; i++ )
	{
		if ( !MPlayer || MPlayer->missionSettings.variants || pVariants[i]->isDesignerMech() )
		{
			purchaseMechs.push_back(std::make_unique<LogisticsMech>(pVariants[i], -1));
			catalog.push_back({mc2purchase::chassisSource(pVariants[i]->getFileName()),
				pVariants[i]->getName(), pVariants[i]->getMaxWeight(), pVariants[i]->getChassis()->isVehicle()});
		}
	}
	const char* campaignOwner = LookupModOwner(LogisticsData::instance->getCampaignName().c_str());
	purchaseGroups = mc2purchase::group(catalog, campaignOwner ? campaignOwner : "");
	purchaseKeyboardGroup = 0;
	purchaseGroupNames.clear();
	for (const auto& group : purchaseGroups)
		purchaseGroupNames.push_back(ModDisplayName(group.source) + (group.vehicle ? " Vehicles" : " Mechs"));

	if ( !pSelMech )
	{
		selectFirstBuyableMech();
		pSelMech = purchaseSelection;
	}

	status = RUNNING;
	acceptPressed = 0;

	inventoryListBox.setOrange( 1 );
	
	
	setMech( pSelMech );

	pDragMech = nullptr;

}
//-------------------------------------------------------------------------------------------------

void MechPurchaseScreen::end()
{
	if ( !acceptPressed && status != MAINMENU )
	{ 
		// sell all current stuff
		auto list = LogisticsData::instance->getInventory();
		for ( auto iter = list.rbegin(); iter != list.rend(); ++iter )
		{
			// A deployed unit is not part of this purchase; selling it by variant would destroy another snapshot entry (HUNT-027 04).
			if ( (*iter)->getForceGroup() )
				continue;
			LogisticsData::instance->sellMech( (*iter) );
		}


		unsigned long base, color1, color2;
		for (auto & prevInventoryElem : prevInventory)
		{
			prevInventoryElem.getColors(base, color1, color2);
			LogisticsData::instance->addMechToInventory( prevInventoryElem.getVariant(), prevInventoryElem.getPilot(),
				prevInventoryElem.getForceGroup(), true );
			// The overload above never sets colors: carry the snapshot colors onto the mech it just appended.
			auto restored = LogisticsData::instance->getInventory();
			if ( !restored.empty() )
			{
				restored.back()->setColors( base, color1, color2 );
				restored.back()->damage = prevInventoryElem.damage;
			}
		}
		LogisticsData::instance->extra.stock = openingStock;
		// Cancel returns the opening balance exactly; selling a purchase that was free (infinite money) must not pay out.
		if ( openingCBills )
			LogisticsData::instance->addCBills( *openingCBills - LogisticsData::instance->getCBills() );

	}

	inventoryListBox.removeAllItems(true);

	mechDisplay.setMech( nullptr );
	mechDisplay.setReferenceMech( nullptr );
	purchaseSelection = nullptr;
	shopSort = {};
	purchaseMechs.clear();
	purchaseGroups.clear();
	purchaseGroupNames.clear();
	purchaseKeyboardGroup = 0;
	pDragMech = nullptr;
}

//-------------------------------------------------------------------------------------------------

void MechPurchaseScreen::setMech( LogisticsMech* pMech, bool FromLB )
{
	if ( status == RUNNING )
	{
		if ( FromLB ) // clicked on a disabled item
		{
			if ( !flashTime )
				flashTime = .000001f;
		}
		
		if ( FromLB ) // clicked on a disabled item
		{
			inventoryListBox.SelectItem( -1 );
			purchaseSelection = nullptr;

		}
		mechDisplay.setMech( pMech );		

	}
}

//-------------------------------------------------------------------------------------------------

void MechPurchaseScreen::beginDrag( LogisticsMech* pMech )
{
	if ( status != RUNNING )
		return;
	
	if ( !pDragMech )
	{
		pDragMech = pMech;
	}

	MechListBox::initIcon( pMech, dragIcon );

	if ( inventoryListBox.pointInside( userInput->getMouseDragX(),
		userInput->getMouseDragY() ) )
	{
		dragStartLeft = true;
		inventoryListBox.dimItem( pMech, true );
	}
	else 
	{
		dragStartLeft = false;
	}
}

void MechPurchaseScreen::endDrag( )
{
	if ( pDragMech )
	{
	
		if ( inventoryListBox.pointInside( userInput->getMouseX(),
			userInput->getMouseY() ) )
		{
			if ( !dragStartLeft )
			{
				addMech( pDragMech );
			}
		}
		else
		{
			if ( dragStartLeft )
				removeMech( pDragMech );
		}
	}

	inventoryListBox.undimAll();

	pDragMech = nullptr;
}


//-------------------------------------------------------------------------------------------------

int	MechPurchaseScreen::handleMessage( unsigned long what, unsigned long who )
{
	if ( status == RUNNING )
	{
		switch (who)
		{
			case MB_MSG_ADD:
				if ( INVENTORY_ID == what )
				{
					int index = inventoryListBox.GetSelectedItem();
					if ( index != -1 )
					{
						aListItem* pItem = inventoryListBox.GetItem( index );
						if ( pItem )
						{
							LogisticsMech* pMech = (static_cast<MechListBoxItem*>(pItem))->getMech();
							if ( pMech )
							{
								int oldCount = LogisticsData::instance->getVariantsInInventory( pMech->getVariant(), false );
								if ( LogisticsData::instance->sellMech( pMech ) && ( oldCount < 2 ) )
									(static_cast<MechListBoxItem*>(pItem))->resetMech( );
							}
						}                                    
					}
				}

				else
					addSelectedMech();
					soundSystem->playDigitalSample( LOG_SELECT );		
				break;
			case MB_MSG_REMOVE:
				removeSelectedMech();
				break;
			case MB_MSG_NEXT:
				acceptPressed = true;
				status = DOWN;
				break;
			case MB_MSG_PREV:
				status = DOWN;
				break;
			case MB_MSG_MAINMENU:
				status = MAINMENU;
				break;
		}
	}

	return 0;

}

//-------------------------------------------------------------------------------------------------

void MechPurchaseScreen::addSelectedMech()
{
	LogisticsMech* pMech = purchaseSelection;
	if ( pMech )
	{
		addMech( pMech );
	}


}

void MechPurchaseScreen::addMech( LogisticsMech* pMech )
{
	if (!LogisticsData::instance->purchaseMech(pMech->getVariant()))
	{
		flashTime = .0001f;
		return;
	}
	// Keep the purchased 'Mech on the detail panel even when the purchase spends the last C-Bills.
	purchaseSelection = pMech;
	setMech(pMech);

		for ( int i = 0; i < inventoryListBox.GetItemCount(); i++ )
		{
			LogisticsMech* rowMech = (static_cast<MechListBoxItem*>(inventoryListBox.GetItem(i)))->getMech();
			if ( rowMech && rowMech->getVariant() == pMech->getVariant() )
			{
				return;
			}
		}

		if ( !matchesCategory( pMech ) )
			return;
		MechListBoxItem* pItem = new MechListBoxItem( pMech, 1 );
		inventoryListBox.AddItem( pItem );
}

//-------------------------------------------------------------------------------------------------

void MechPurchaseScreen::removeSelectedMech()
{
	LogisticsMech* pMech = inventoryListBox.getCurrentMech();
	if ( pMech )
	{
		removeMech( pMech );
	}
}

void MechPurchaseScreen::removeMech( LogisticsMech* pMech )
{
	int index = inventoryListBox.GetSelectedItem();
	aListItem* pItem = inventoryListBox.GetItem( index );

	int oldCount = LogisticsData::instance->getVariantsInInventory( pMech->getVariant(), false );
	if ( LogisticsData::instance->sellMech( pMech ) && ( oldCount < 2 ) )
	{
		inventoryListBox.RemoveItem( pItem, true );
	}

	if ( !inventoryListBox.GetItemCount() )
	{
		selectFirstBuyableMech();
	}
	else if ( -1 == inventoryListBox.GetSelectedItem() )
		inventoryListBox.SelectItem( 0 );

}

bool MechPurchaseScreen::selectFirstBuyableMech()
{
	for ( const auto& group : purchaseGroups )
	{
		if (!group.open) continue;
		for (const auto i : mc2purchase::validItems(group, purchaseMechs.size()))
		{
			if (matchesCategory(purchaseMechs[i].get()) && LogisticsData::instance->canPurchaseMech(purchaseMechs[i]->getVariant()))
			{
				purchaseSelection = purchaseMechs[i].get();
				return true;
			}
		}
	}

	return false;
}

void MechPurchaseScreen::renderPurchaseGroups(int xOffset, int yOffset)
{
	if (!ImGui::GetCurrentContext()) return;
	float sx, sy, ox, oy;
	aObject::getCanvasTransform(sx, sy, ox, oy);
	ImGui::SetNextWindowPos(ImVec2((rects[1].left() + xOffset) * sx + ox, (rects[1].top() + yOffset) * sy + oy));
	ImGui::SetNextWindowSize(ImVec2(rects[1].width() * sx, rects[1].height() * sy));
	auto pageColor = [](std::uint32_t argb) {
		return ImVec4(((argb >> 16) & 0xff) / 255.f, ((argb >> 8) & 0xff) / 255.f,
			(argb & 0xff) / 255.f, ((argb >> 24) & 0xff) / 255.f);
	};
	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.025f, 0.04f, 0.06f, 1));
	ImGui::PushStyleColor(ImGuiCol_Text, pageColor(mc2::logistics_ui::kShopTextColor));
	ImGui::PushStyleColor(ImGuiCol_Header, pageColor(mc2::logistics_ui::kShopSelectionColor));
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.23f, 0.56f, 0.85f, 1));
	ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.36f, 0.59f, 0.76f, 1));
	ImGui::PushStyleColor(ImGuiCol_Button, pageColor(mc2::logistics_ui::kShopSelectionColor));
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.23f, 0.56f, 0.85f, 1));
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.36f, 0.59f, 0.76f, 1));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(3 * sx, 3 * sy));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
	ImFont* pageFont = static_cast<ImFont*>(GuiRuntime::FindUiFont(mc2::logistics_ui::kShopFontFamily, mc2::logistics_ui::kShopFontSize));
	const bool purchaseWindowOpen = ImGui::Begin("##purchase_sources", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse);
	if (purchaseWindowOpen && pageFont) ImGui::PushFont(pageFont);
	if (purchaseWindowOpen)
	{
		// The font atlas already follows display DPI; scale only relative to the 1080p canvas.
		ImGui::SetWindowFontScale(sy * .75f * 1080.f / ImGui::GetIO().DisplaySize.y);
		// Unit-type category grid (4 per row); the active category is green.
		for (int c = 0; c < mc2purchase::kCategoryCount; ++c)
		{
			const auto cat = static_cast<mc2purchase::Category>(c);
			const bool active = cat == purchaseCategory;
			if (c % 4) ImGui::SameLine();
			if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.55f, 0.12f, 1));
			if (ImGui::Button(mc2purchase::categoryLabel(cat), ImVec2(50 * sx, 0)) && !active)
			{
				purchaseCategory = cat;
				fillStorageList();
				inventoryListBox.SelectItem(inventoryListBox.GetItemCount() ? 0 : -1);
				if (purchaseSelection && !matchesCategory(purchaseSelection)) { purchaseSelection = nullptr; setMech(nullptr); }	// no hidden pick for F8
			}
			if (active) ImGui::PopStyleColor();
		}
		ImGui::NewLine();

		// Shared column geometry: chassis icon, name, tons, armour, speed, price. The scrollbar width is reserved
		// so the heading row stays lined up with the rows when the list grows a scrollbar.
		const float lineH = ImGui::GetTextLineHeight();
		const float iconH = lineH * 2.f, iconW = iconH * 0.85f;
		const float gap = ImGui::GetStyle().ItemSpacing.x;
		const float contentW = std::max(1.f, ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize);
		const float leftSkip = iconW + gap;
		const float rest = std::max(1.f, contentW - leftSkip);
		static constexpr float kColFrac[5] = { 0.32f, 0.13f, 0.15f, 0.15f, 0.25f };
		float colX[5] = { leftSkip, 0.f, 0.f, 0.f, 0.f }, colW[5] = {};
		for (int c = 0; c < 5; ++c)
		{
			if (c) colX[c] = colX[c - 1] + colW[c - 1];
			colW[c] = rest * kColFrac[c];
		}
		const auto fitCellText = []( std::string text, float width ) {
			ImFont* font = ImGui::GetFont();
			const float size = ImGui::GetFontSize();
			if ( !font || width <= 0.f ) return text;
			if ( font->CalcTextSizeA( size, FLT_MAX, 0.f, text.c_str() ).x <= width ) return text;
			while ( text.size() > 1 && font->CalcTextSizeA( size, FLT_MAX, 0.f, ( text + ".." ).c_str() ).x > width )
				text.pop_back();
			text += "..";
			return text;
		};
		// Heading row: MECH label + the four clickable column headings (first click sorts, second reverses).
		{
			const ImVec2 headPos = ImGui::GetCursorScreenPos();
			const float headerH = ImGui::GetFrameHeight();
			ImDrawList* dl = ImGui::GetWindowDrawList();
			dl->AddText( ImVec2( headPos.x + colX[0], headPos.y + ( headerH - lineH ) * 0.5f ),
				ImGui::GetColorU32( pageColor( mc2::logistics_ui::kShopHeaderColor ) ), "MECH" );
			for ( int c = 0; c < mc2::logistics_ui::kShopDataColumnCount; ++c )
			{
				const auto column = static_cast<mc2::logistics_ui::ShopColumn>( c );
				const bool activeColumn = shopSort.active && shopSort.column == column;
				std::string label = mc2::logistics_ui::shopColumnLabel( column );
				if ( activeColumn ) label += shopSort.descending ? "v" : "^";
				ImGui::SetCursorScreenPos( ImVec2( headPos.x + colX[c + 1], headPos.y ) );
				ImGui::PushID( "##shop_col" );
				ImGui::PushID( c );
				ImGui::PushStyleColor( ImGuiCol_Text, pageColor( activeColumn ? mc2::logistics_ui::kShopTextColor : mc2::logistics_ui::kShopNameColor ) );
				if ( ImGui::Button( fitCellText( label, std::max( 1.f, colW[c + 1] - 4.f ) ).c_str(),
					ImVec2( std::max( 1.f, colW[c + 1] - 2.f ), headerH ) ) )
					shopSort = mc2::logistics_ui::shopSortAfterClick( shopSort, column );
				ImGui::PopStyleColor();
				ImGui::PopID();
				ImGui::PopID();
			}
			ImGui::SetCursorScreenPos( ImVec2( headPos.x, headPos.y + headerH + gap * 0.5f ) );
		}

		// The rows a group shows: its valid items in the active category, in the chosen sort order (F7 cycles them).
		const auto shown = [&](const mc2purchase::Group& group) {
			auto items = mc2purchase::validItems(group, purchaseMechs.size());
			std::erase_if(items, [&](std::size_t i) { return !matchesCategory(purchaseMechs[i].get()); });
			if (shopSort.active && items.size() > 1)
			{
				const auto keyOf = [&](std::size_t i) {
					const auto* m = purchaseMechs[i].get();
					return mc2::logistics_ui::ShopRowKey{ m->getMaxWeight(), m->getArmor(), m->getDisplaySpeed().value_or(-1), m->getCost() };
				};
				std::stable_sort(items.begin(), items.end(), [&](std::size_t a, std::size_t b) {
					return mc2::logistics_ui::shopRowLess(keyOf(a), keyOf(b), shopSort);
				});
			}
			return items;
		};
		// F6 source / Space open-close / F7 next mech / F8 buy: keyboard-only, no on-screen hint.
		const auto* keys = input::getKeyboardInfo();
		if (!purchaseGroups.empty()) {
			if (keys->last_state_[mc2::platform::ScanCode(mc2::platform::Key::F6)] == static_cast<int>(input::KS_PRESSED))
				purchaseKeyboardGroup = (purchaseKeyboardGroup + 1) % purchaseGroups.size();
			if (keys->last_state_[mc2::platform::ScanCode(mc2::platform::Key::Space)] == static_cast<int>(input::KS_PRESSED))
				purchaseGroups[purchaseKeyboardGroup].open = !purchaseGroups[purchaseKeyboardGroup].open;
			auto& group = purchaseGroups[purchaseKeyboardGroup];
			const auto valid = shown(group);
			if (keys->last_state_[mc2::platform::ScanCode(mc2::platform::Key::F7)] == static_cast<int>(input::KS_PRESSED) && !valid.empty()) {
				auto selected = std::find_if(valid.begin(), valid.end(), [&](auto i) { return purchaseMechs[i].get() == purchaseSelection; });
				if (selected == valid.end() || ++selected == valid.end()) selected = valid.begin();
				group.open = true;
				purchaseSelection = purchaseMechs[*selected].get();
				inventoryListBox.SelectItem(-1); setMech(purchaseSelection);
			}
			if (keys->last_state_[mc2::platform::ScanCode(mc2::platform::Key::F8)] == static_cast<int>(input::KS_PRESSED) && purchaseSelection && matchesCategory(purchaseSelection))
				addMech(purchaseSelection);
		}
		bool anyShown = false;
		for (const auto& group : purchaseGroups)
			if (!shown(group).empty()) { anyShown = true; break; }
		if (!anyShown)
			ImGui::TextUnformatted("Nothing for sale");
		if (flashTime && purchaseSelection && !cheatInfiniteMoney() && purchaseSelection->getCost() > LogisticsData::instance->getCBills())
			ImGui::TextUnformatted(std::format("Not enough C-Bills (needs {}, you have {})",
				mc2::shell::grouped(std::to_string(purchaseSelection->getCost())),
				mc2::shell::grouped(std::to_string(LogisticsData::instance->getCBills()))).c_str());
		for (std::size_t g = 0; g < purchaseGroups.size(); ++g)
		{
			auto& group = purchaseGroups[g];
			ImGui::PushID(group.source.c_str());
			ImGui::PushID(group.vehicle ? 1 : 0);
			ImGui::SetNextItemOpen(group.open, ImGuiCond_Always);
			const std::string title = std::format("{}{} ({})", g == purchaseKeyboardGroup ? "> " : "", purchaseGroupNames[g], shown(group).size());
			group.open = ImGui::CollapsingHeader(title.c_str());
			if (!group.open && purchaseSelection)
				for (const auto i : mc2purchase::validItems(group, purchaseMechs.size()))
					if (purchaseSelection == purchaseMechs[i].get()) { purchaseSelection = nullptr; setMech(nullptr); }
			if (group.open) for (const auto i : shown(group))
			{
				auto* mech = purchaseMechs[i].get();
				ImGui::PushID(static_cast<int>(i));
				const bool buyable = LogisticsData::instance->canPurchaseMech(mech->getVariant()).has_value();
				const bool selected = purchaseSelection == mech;
				const ImVec2 rowPos = ImGui::GetCursorScreenPos();
				const bool picked = ImGui::Selectable("##row", selected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(contentW, iconH));
				{
					aObject icon;
					MechListBox::initIcon(mech, icon);
					float u0, v0, u1, v1;
					icon.getUVs(u0, v0, u1, v1);
					const DWORD sourceId = mc2::textures::sourceId(icon.getTextureHandle());
					const uint64_t tex = sourceId && sourceId != 0xffffffff ? gos_GetUiTextureId(sourceId) : 0;
					auto* dl = ImGui::GetWindowDrawList();
					if (tex) dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), rowPos, ImVec2(rowPos.x + iconW, rowPos.y + iconH), ImVec2(u0, v0), ImVec2(u1, v1));
					const float textY = rowPos.y + (iconH - lineH) * 0.5f;
					auto cell = [&]( int columnIndex, const std::string& text, std::uint32_t color, bool alignRight, float y ) {
						const float x = rowPos.x + colX[columnIndex];
						const float w = colW[columnIndex] - gap * 0.5f;
						if (w <= 0.f) return;
						const std::string fitted = fitCellText(text, w);
						const float textW = ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.f, fitted.c_str()).x;
						const float drawX = alignRight ? x + std::max(0.f, w - textW) : x;
						dl->PushClipRect(ImVec2(x, rowPos.y), ImVec2(x + w, rowPos.y + iconH), true);
						dl->AddText(ImVec2(drawX, y), ImGui::GetColorU32(pageColor(color)), fitted.c_str());
						dl->PopClipRect();
					};
					const std::uint32_t nameColor = !buyable ? mc2::logistics_ui::kShopDimColor
						: selected ? mc2::logistics_ui::kShopTextColor : mc2::logistics_ui::kShopNameColor;
					const std::uint32_t valueColor = !buyable ? mc2::logistics_ui::kShopDimColor : mc2::logistics_ui::kShopTextColor;
					cell(0, mech->getChassisDisplayName(), nameColor, false, rowPos.y);
					cell(0, mech->getName(), !buyable ? mc2::logistics_ui::kShopDimColor
						: selected ? mc2::logistics_ui::kShopTextColor : mc2::logistics_ui::kShopHeaderColor, false, rowPos.y + lineH);
					cell(1, std::format("{:.0f} t", mech->getMaxWeight()), valueColor, true, textY);
					cell(2, std::to_string(mech->getArmor()), valueColor, true, textY);
					cell(3, std::to_string(mech->getDisplaySpeed().value_or(-1)), valueColor, true, textY);
					cell(4, mc2::shell::grouped(std::to_string(mech->getCost())), valueColor, true, textY);
				}
				if (picked)
				{
					purchaseSelection = mech;
					inventoryListBox.SelectItem(-1);
					setMech(mech);
					if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) addMech(mech);
				}
				if (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter)) addMech(mech);
				if (buyable && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) beginDrag(mech);
				ImGui::PopID();
			}
			ImGui::PopID();
			ImGui::PopID();
		}
	}
	if (purchaseWindowOpen && pageFont) ImGui::PopFont();
	ImGui::End();
	ImGui::PopStyleVar(2);
	ImGui::PopStyleColor(8);
}




//*************************************************************************************************
// end of file ( MechPurchaseScreen.cpp )
