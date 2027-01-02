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
#include "feedback_rules.h"
#include "campaign_shell.h"
#include "imgui.h"
#include "../GameOS/gameos/ui_texture.h"
#include "../mclib/texture_assets.h"
#include "../GameOS/gameos/gos_input.h"

MechPurchaseScreen* MechPurchaseScreen::s_instance = nullptr;

// Interactive cheat gate
// The launcher writes these into launcher_env.json, which main() applies after static initialization, so they
// are read at first use rather than in a namespace-scope initializer.
// A shop row names the chassis in capitals and then the variant's own part: "SHOOTIST  Prime" for "Shootist Prime", the whole variant when it does not start with the chassis.
static std::string shopRowLabel(std::string chassis, const std::string& variant)
{
	for (auto& c : chassis) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	std::string part = variant;
	const std::size_t space = variant.find(' ');
	const std::string first = variant.substr(0, space);
	if (first.size() == chassis.size() &&
		std::equal(first.begin(), first.end(), chassis.begin(), [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == b; }))
	{
		const std::size_t start = space == std::string::npos ? space : variant.find_first_not_of(' ', space);
		if (start == std::string::npos) return chassis;
		part = variant.substr(start);
	}
	return chassis + "  " + part;
}

// Stop at a UTF-8 character boundary, leaving room for the group count or the scrollbar.
static std::string shopLabel(std::string text, float width)
{
	for (char& c : text) if (c == '\n' || c == '\r') c = ' ';
	if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
	const char* end = nullptr;
	ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), std::max(1.f, width - ImGui::CalcTextSize("...").x), 0.f, text.c_str(), nullptr, &end);
	return std::string(text.c_str(), end) + "...";
}

// S / M / L legend over the foot of the loadout list of the 'Mech on show (the list the letters belong to), in the range colours.
// Returns the height in page units the list gives up to it: the legend line plus four units of air.
static long renderRangeLegend(int xOffset, int yOffset)
{
	if (!ImGui::GetCurrentContext()) return 0;
	float sx, sy, ox, oy;
	aObject::getCanvasTransform(sx, sy, ox, oy);
	ImFont* const font = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", std::max(12, static_cast<int>(std::lround(14.f * sy)))));
	if (font) ImGui::PushFont(font);
	static constexpr const char* names[3] = { "short", "medium", "long" };
	// the loadout list is 227x165 at 491,345 of the page (data/defs/ui/packages/default/game/mcl_mechinfo.fit)
	float x = (491 + 4 + xOffset) * sx + ox;
	const float line = ImGui::GetTextLineHeight();
	const float y = (345 + 165 - 2 + yOffset) * sy + oy - line;
	for (int r = 0; r < 3; ++r)
	{
		const std::uint32_t argb = mc2::logistics_ui::kRangeColors[r];
		const std::string text = std::format("({}) {}", mc2::logistics_ui::kRangeLetters[r], names[r]);
		ImGui::GetForegroundDrawList()->AddText(ImVec2(x, y), IM_COL32((argb >> 16) & 0xff, (argb >> 8) & 0xff, argb & 0xff, 255), text.c_str());
		x += ImGui::CalcTextSize(text.c_str()).x + 12.f * sx;
	}
	if (font) ImGui::PopFont();
	return 4 + static_cast<long>(std::ceil(line / sy));
}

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
	defsHelpTextKey = "game.mcl_mdollar.text.help_text";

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
	(*std::format_to_n( tmp, sizeof(tmp) - 1, "{} ", mc2::shell::grouped( std::to_string( amount ) )).out = '\0');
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

	if ( pCurSell )
		lastStorageVariant = pCurSell->getVariant();

	// The Mech picked in the shop stays on show when it cannot be afforded (after a purchase, too); only BUY goes grey.
	if ( pCurBuy )
	{
		if ( !LogisticsData::instance->canPurchaseMech( pCurBuy->getVariant() ) )	// money and remaining stock
		{
			pCurBuy = nullptr;
		}

		setMech( purchaseSelection );

	}
	else
		setMech( pCurSell );
	mechDisplay.setCompareVariant( compareVariant() );

	buttons[1].disable( pCurBuy ? 0 : 1 );
	std::string buyReason;
	if ( !pCurBuy && purchaseSelection && !cheatInfiniteMoney()
		&& purchaseSelection->getCost() > LogisticsData::instance->getCBills() )
		buyReason = std::format( "Not enough C-Bills (need {} more).",
			mc2::shell::grouped( std::to_string( purchaseSelection->getCost() - LogisticsData::instance->getCBills() ) ) );
	else if ( pCurBuy )
		buyReason = std::format( "Costs {} C-Bills, {} left.", mc2::shell::grouped( std::to_string( pCurBuy->getCost() ) ),
			mc2::shell::grouped( std::to_string( LogisticsData::instance->getCBills() - pCurBuy->getCost() ) ) );
	setDefsElementHelpReason( "game.mcl_mdollar.button.buy_button", buyReason );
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
	aObject::beginTextBridge( tbSx, tbSy, 1.35f, tbOx, tbOy );
	inventoryListBox.move( xOffset, yOffset);
	inventoryListBox.render();
	inventoryListBox.move( -xOffset, -yOffset );

	aObject::endTextBridge();
	aObject::endGuiBridge();

	if ( purchaseSelection || inventoryListBox.GetSelectedItem() != -1 )
	{
		const long reserve = renderRangeLegend(xOffset, yOffset);
		const char* key = "game.mcl_mechinfo.list.loadout";
		long x, y, w, h;
		if ( reserve && mechDisplay.getDefsElementBaseRect(key, x, y, w, h) )
		{
			// Match the list's two-unit inset and 16-unit rows: the last row ends above the legend.
			const long rows = std::max(1L, (h - reserve - 2) / 16);
			mechDisplay.setDefsElementRect(key, x, y, w, 2 + 16 * rows);
		}
	}
	mechDisplay.render( xOffset, yOffset );

	LogisticsScreen::render( xOffset, yOffset );
	renderPurchaseGroups(xOffset, yOffset);
	if ( purchaseSelection || inventoryListBox.GetSelectedItem() != -1 )
		renderRangeLegend(xOffset, yOffset);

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

// The owned 'Mech a shop 'Mech is compared with: the one last selected in storage while it is still owned, else the heaviest.
const LogisticsVariant* MechPurchaseScreen::compareVariant() const
{
	const LogisticsVariant* heaviest = nullptr;
	float heaviestTons = -1.f;
	bool lastOwned = false;
	for ( auto& owned : LogisticsData::instance->getInventory() )
	{
		const LogisticsVariant* variant = owned->getVariant();
		lastOwned = lastOwned || variant == lastStorageVariant;
		if ( owned->getMaxWeight() > heaviestTons )
		{
			heaviestTons = owned->getMaxWeight();
			heaviest = variant;
		}
	}
	return lastOwned ? lastStorageVariant : heaviest;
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
	lastStorageVariant = nullptr;
	purchaseMechs.clear();
	LogisticsMech* pSelMech = nullptr;
	oldCBillsAmount = LogisticsData::instance->getCBills();
	// Returning from the main menu resumes the same transaction.
	if ( !openingCBills )
	{
		prevInventory.clear();
		openingCBills = LogisticsData::instance->getCBills();
		openingStock = LogisticsData::instance->extra.stock;
		for ( auto* mech : LogisticsData::instance->getInventory() )
			if ( !mech->getForceGroup() )
				prevInventory.push_back( *mech );
	}
	purchaseCategory = mc2purchase::Category::All;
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
		purchaseGroupNames.push_back(ModDisplayName(group.source) + (group.vehicle ? " Vehicles" : " 'Mechs"));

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
			LogisticsData::instance->sellMech( (*iter), false );	// the restore below puts every unit back, so the last-unit rule must not stop this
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
	mechDisplay.setCompareVariant( nullptr );
	openingCBills.reset();
	purchaseSelection = nullptr;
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
				{
					const bool bought = addSelectedMech();
					soundSystem->playDigitalSample( mc2::feedback::purchaseSound( bought ) == mc2::feedback::PurchaseSound::Select ? LOG_SELECT : INVALID_GUI );
				}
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

bool MechPurchaseScreen::addSelectedMech()
{
	LogisticsMech* pMech = purchaseSelection;
	return pMech && addMech( pMech );
}

bool MechPurchaseScreen::addMech( LogisticsMech* pMech )
{
	if ( status != RUNNING )
		return false;
	if (!LogisticsData::instance->purchaseMech(pMech->getVariant()))
	{
		flashTime = .0001f;
		return false;
	}

		for ( int i = 0; i < inventoryListBox.GetItemCount(); i++ )
		{
			LogisticsMech* rowMech = (static_cast<MechListBoxItem*>(inventoryListBox.GetItem(i)))->getMech();
			if ( rowMech && rowMech->getVariant() == pMech->getVariant() )
			{
				return true;
			}
		}

		if ( !matchesCategory( pMech ) )
			return true;
		MechListBoxItem* pItem = new MechListBoxItem( pMech, 1 );
		inventoryListBox.AddItem( pItem );
		return true;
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
	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.025f, 0.04f, 0.06f, 1));
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.85f, 0.9f, 0.94f, 1));
	ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.0f, 0.18f, 0.32f, 1));
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.0f, 0.3f, 0.5f, 1));
	ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.0f, 0.4f, 0.6f, 1));
	ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(100, 100, 100, 255));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(3 * sx, 3 * sy));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
	// Compact headings so the list shows whole rows without cutting the last one.
	const ImGuiStyle& style = ImGui::GetStyle();
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, 2.f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 0.f));
	if (ImGui::Begin("##purchase_sources", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse))
	{
		// The page's own face (the "agency" slot the other pages use), sized from the canvas scale.
		ImFont* const pageFont = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", std::max(12, static_cast<int>(std::lround(16.f * sy)))));
		if (pageFont) ImGui::PushFont(pageFont);
		// Unit-type category grid (4 per row); the active category takes the page's light blue.
		// Two rows of even buttons across the list: ALL / 'MECHS / VEHICLES, then LIGHT / MEDIUM / HEAVY / ASSAULT.
		const float gap = 4.f * sx;
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
		for (int c = 0; c < mc2purchase::kCategoryCount; ++c)
		{
			const auto cat = static_cast<mc2purchase::Category>(c);
			const bool active = cat == purchaseCategory;
			const int perRow = c < 3 ? 3 : 4;
			if (c != 0 && c != 3) ImGui::SameLine();
			if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.4f, 0.6f, 1));
			const std::string label = cat == mc2purchase::Category::Mechs ? std::string("'MECHS") : std::string(mc2purchase::categoryLabel(cat));
			const float buttonW = std::floor((ImGui::GetContentRegionMax().x - ImGui::GetCursorStartPos().x - gap * (perRow - 1)) / perRow);
			if (ImGui::Button(label.c_str(), ImVec2(buttonW, 0)) && !active)
			{
				purchaseCategory = cat;
				fillStorageList();
				if (purchaseSelection && !matchesCategory(purchaseSelection)) purchaseSelection = nullptr;	// no hidden pick for F8
				inventoryListBox.SelectItem(!purchaseSelection && inventoryListBox.GetItemCount() ? 0 : -1);
				setMech(purchaseSelection ? purchaseSelection : inventoryListBox.getCurrentMech());	// an empty category clears the preview
			}
			if (active) ImGui::PopStyleColor();
		}
		ImGui::PopStyleVar();
		// Column headings: a click sorts by it, a second click turns the order. Heading and figures of a column share its right edge.
		static constexpr float colFrac[5] = { 0.f, 0.17f, 0.40f, 0.62f, 1.f };	// column edges: tons, armor, speed, price, end
		const float listIconH = ImGui::GetTextLineHeight() * 2.f;
		const float colStart = ImGui::GetCursorPosX() + listIconH * 0.85f + 4.f;
		// the bar stops where the rows stop: the list's scroll bar takes its width off the right
		const float colWidth = std::max(1.f, ImGui::GetContentRegionAvail().x - listIconH * 0.85f - 4.f - ImGui::GetStyle().ScrollbarSize);
		ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(1.f, 0.5f));
		static float figuresLeft = -1.f;	// where the rows put their figures last frame: a heading takes its right edge from them, so the two always meet
		{
			using mc2::logistics_ui::ShopSort;
			static constexpr const char* headings[4] = { "Tons", "Armor", "Speed", "Price" };
			static constexpr ShopSort sorts[4] = { ShopSort::Tons, ShopSort::Armor, ShopSort::Speed, ShopSort::Price };
			for (int h = 0; h < 4; ++h)
			{
				if (h) ImGui::SameLine(0.f, 0.f);
				ImGui::SetCursorPosX(colStart + colFrac[h] * colWidth);
				const bool sorted = shopSort == sorts[h];
				const std::string text = std::format("{}{}", headings[h], sorted ? (shopDescending ? " v" : " ^") : "");
				const bool clicked = ImGui::Button(("##sort" + std::to_string(h)).c_str(), ImVec2((colFrac[h + 1] - colFrac[h]) * colWidth, 0));
				const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
				const float right = figuresLeft >= 0.f ? figuresLeft + colFrac[h + 1] * colWidth - style.FramePadding.x : hi.x - style.FramePadding.x;
				ImGui::GetWindowDrawList()->AddText(ImVec2(right - ImGui::CalcTextSize(text.c_str()).x, lo.y + (hi.y - lo.y - ImGui::GetTextLineHeight()) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
				if (clicked) mc2::logistics_ui::clickShopHeading(shopSort, shopDescending, sorts[h]);
			}
		}
		ImGui::PopStyleVar();
		// The rows a group shows: its valid items in the active category (F7 cycles them, the header counts them).
		const auto shown = [&](const mc2purchase::Group& group) {
			auto items = mc2purchase::validItems(group, purchaseMechs.size());
			std::erase_if(items, [&](std::size_t i) { return !matchesCategory(purchaseMechs[i].get()); });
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
			ImGui::TextUnformatted(std::format("Need {} more C-Bills",
				mc2::shell::grouped(std::to_string(purchaseSelection->getCost() - LogisticsData::instance->getCBills()))).c_str());
		// The list scrolls in whole rows: a group heading is as tall as a row, the child is a whole number of rows
		// tall, and the wheel and the scroll offset move by rows, so no row is ever cut through its numbers.
		const float rowPitch = std::max(1.f, ImGui::GetTextLineHeight() * 2.f);
		const float listH = std::floor(ImGui::GetContentRegionAvail().y / rowPitch) * rowPitch;
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
		ImGui::BeginChild("##purchase_rows", ImVec2(0.f, std::max(rowPitch, listH)), false, ImGuiWindowFlags_NoScrollWithMouse);
		ImGui::PopStyleVar();
		{
			const float maxScroll = ImGui::GetScrollMaxY();
			float scroll = ImGui::GetScrollY();
			if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::GetIO().MouseWheel != 0.f)
				scroll -= ImGui::GetIO().MouseWheel * 2.f * rowPitch;
			scroll = std::clamp(std::round(scroll / rowPitch) * rowPitch, 0.f, maxScroll);
			if (maxScroll - scroll < rowPitch * 0.5f) scroll = maxScroll;	// the end of the list stays reachable
			if (scroll != ImGui::GetScrollY()) ImGui::SetScrollY(scroll);
		}
		for (std::size_t g = 0; g < purchaseGroups.size(); ++g)
		{
			auto& group = purchaseGroups[g];
			ImGui::PushID(group.source.c_str());
			ImGui::PushID(group.vehicle ? 1 : 0);
			ImGui::SetNextItemOpen(group.open, ImGuiCond_Always);
			const std::string count = std::format(" ({})", shown(group).size());
			const std::string title = shopLabel(purchaseGroupNames[g], colWidth - ImGui::CalcTextSize(count.c_str()).x) + count;
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, (rowPitch - ImGui::GetTextLineHeight()) * 0.5f));
			group.open = ImGui::CollapsingHeader(title.c_str());
			ImGui::PopStyleVar();
			if (!group.open && purchaseSelection)
				for (const auto i : mc2purchase::validItems(group, purchaseMechs.size()))
					if (purchaseSelection == purchaseMechs[i].get()) { purchaseSelection = nullptr; setMech(nullptr); }
			std::vector<mc2::logistics_ui::ShopRow> sortedRows;
			if (group.open)
				for (const auto i : shown(group))
				{
					const auto* m = purchaseMechs[i].get();
					sortedRows.push_back({ i, m->getMaxWeight(), m->getArmor(), m->getDisplaySpeed().value_or(-1), m->getCost() });
				}
			mc2::logistics_ui::sortShopRows(sortedRows, shopSort, shopDescending);
			for (const auto& sortedRow : sortedRows)
			{
				const auto i = sortedRow.index;
				auto* mech = purchaseMechs[i].get();
				ImGui::PushID(static_cast<int>(i));
				const bool buyable = LogisticsData::instance->canPurchaseMech(mech->getVariant()).has_value();
				// The row carries the chassis icon the legacy list drew; the label sits right of it.
				const float iconH = ImGui::GetTextLineHeight() * 2.f, iconW = iconH * 0.85f;
				const ImVec2 rowPos = ImGui::GetCursorScreenPos();
				const std::string label = shopLabel(shopRowLabel(mech->getChassisDisplayName(), mech->getName()), colWidth - style.FramePadding.x);
				const std::string figures[4] = { std::format("{:.0f}", mech->getMaxWeight()), std::to_string(mech->getArmor()),
					sortedRow.speed >= 0 ? std::to_string(sortedRow.speed) : std::string("-"), mc2::shell::grouped(std::to_string(mech->getCost())) };
				if (!buyable)
				{
					const std::uint32_t c = mc2::logistics_ui::kShopDisabledTextColor;
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(((c >> 16) & 0xff) / 255.f, ((c >> 8) & 0xff) / 255.f, (c & 0xff) / 255.f, ((c >> 24) & 0xff) / 255.f));
				}
				const bool picked = ImGui::Selectable("##row", purchaseSelection == mech, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, iconH));
				{
					aObject icon;
					MechListBox::initIcon(mech, icon);
					float u0, v0, u1, v1;
					icon.getUVs(u0, v0, u1, v1);
					const DWORD sourceId = mc2::textures::sourceId(icon.getTextureHandle());
					const uint64_t tex = sourceId && sourceId != 0xffffffff ? gos_GetUiTextureId(sourceId) : 0;
					auto* dl = ImGui::GetWindowDrawList();
					if (tex) dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), rowPos, ImVec2(rowPos.x + iconW, rowPos.y + iconH), ImVec2(u0, v0), ImVec2(u1, v1));
					const float figuresX = rowPos.x + iconW + 4.f, lineH = ImGui::GetTextLineHeight();
					figuresLeft = figuresX;
					const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
					dl->AddText(ImVec2(figuresX, rowPos.y), textColor, label.c_str());
					for (int f = 0; f < 4; ++f)
						dl->AddText(ImVec2(figuresX + colFrac[f + 1] * colWidth - style.FramePadding.x - ImGui::CalcTextSize(figures[f].c_str()).x, rowPos.y + lineH), textColor, figures[f].c_str());
				}
				if (picked)
				{
					purchaseSelection = mech;
					inventoryListBox.SelectItem(-1);
					setMech(mech);
					if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) addMech(mech);
				}
				if (!buyable) ImGui::PopStyleColor();
				if (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter)) addMech(mech);
				if (buyable && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) beginDrag(mech);
				ImGui::PopID();
			}
			ImGui::PopID();
			ImGui::PopID();
		}
		ImGui::EndChild();
		if (pageFont) ImGui::PopFont();
	}
	ImGui::End();
	ImGui::PopStyleVar(4);
	ImGui::PopStyleColor(6);
}




//*************************************************************************************************
// end of file ( MechPurchaseScreen.cpp )
