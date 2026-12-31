#ifndef MECHPURCHASESCREEN_H
#define MECHPURCHASESCREEN_H
/*************************************************************************************************\
MechPurchaseScreen.h			: Interface for the MechPurchaseScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#ifndef LOGISTICSSCREEN_H
#include <map>
#include <optional>
#include <string>
#include <vector>
#include"logisticsscreen.h"
#endif

#include"mechlistbox.h"
#include"logisticsmech.h"
#include"logisticsmechdisplay.h"
#include "purchase_catalog.h"
#include "logistics_ui_guards.h"

class LogisticsMech;

//*************************************************************************************************

/**************************************************************************************************
CLASS DESCRIPTION
MechPurchaseScreen:
**************************************************************************************************/
class MechPurchaseScreen: public LogisticsScreen
{
	public:

		static MechPurchaseScreen* instance() { return s_instance; }

		MechPurchaseScreen();
		~MechPurchaseScreen() override;

		int					init( FitIniFile& file );

		void		begin() override;
		void		end() override;
		void		update() override;
		void		render(int xOffset, int yOffset) override;

		void				setMech( LogisticsMech* pMech, bool bFromLB = 0 );
		void				beginDrag( LogisticsMech* pMech );
		int			handleMessage( unsigned long, unsigned long ) override;

	private:
	
		MechPurchaseScreen( const MechPurchaseScreen& src );
		MechPurchaseScreen& operator=( const MechPurchaseScreen& echPurchaseScreen );

		MechListBox			inventoryListBox;
		std::vector<std::unique_ptr<LogisticsMech>> purchaseMechs;
		std::vector<mc2purchase::Group> purchaseGroups;
		std::vector<std::string> purchaseGroupNames;
		LogisticsMech* purchaseSelection = nullptr;
		std::size_t purchaseKeyboardGroup = 0;
		LogisticsMechDisplay	mechDisplay;

		LogisticsMech*		pDragMech;
		aObject				dragIcon;

		bool				acceptPressed;

		mc2purchase::Category	purchaseCategory = mc2purchase::Category::All;	// the active unit-type filter (both lists)
		bool				matchesCategory( const LogisticsMech* pMech ) const;
		void				fillStorageList();
		const LogisticsVariant*	lastStorageVariant = nullptr;	// the storage Mech last picked: what a shop Mech is compared with
		const LogisticsVariant*	compareVariant() const;
		mc2::logistics_ui::ShopSort	shopSort = mc2::logistics_ui::ShopSort::Listed;
		bool				shopDescending = false;


		static MechPurchaseScreen* s_instance;


		bool				dragStartLeft;

		
		// Copies of the inventory taken in begin() and put back in end(); iterated only, no element address is kept.
		using MECH_LIST = std::vector<LogisticsMech>;
		MECH_LIST		prevInventory;

		float				countDownTime;
		float				curCount;
		float				previousAmount;
		float				oldCBillsAmount;
		std::map<std::string, long, std::less<>>	openingStock;	// pieces in the shop, for Cancel
		std::optional<int>	openingCBills;

		float				flashTime;


	// HELPER FUNCTIONS

		void addSelectedMech();
		void removeSelectedMech();
		void addMech( LogisticsMech* pMech );
		void removeMech( LogisticsMech* pMech );
		void endDrag();
		bool selectFirstBuyableMech();
		void renderPurchaseGroups(int xOffset, int yOffset);



};


//*************************************************************************************************
#endif  // end of file ( MechPurchaseScreen.h )
