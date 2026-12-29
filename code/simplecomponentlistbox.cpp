#include <algorithm>
#include <array>
#include <memory>
#include <vector>
#define SIMPLECOMPONENTLISTBOX_CPP
/*************************************************************************************************\
SimpleComponentListBox.cpp			: Implementation of the SimpleComponentListBox component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"simplecomponentlistbox.h"
#include"../res/strings.res.h"
#include"logisticsvariant.h"
#include"logisticscomponent.h"
#include"logisticsdata.h"
#include"cmponent.h"
#include"unitprofile.h"	// EQUIP-ADD-UI-NAME-1 (S3): equipmentAddUiTextForStringId
#include "mc2fmt.h"
#include "logisticsscreen.h"
#include "loadout_list_lines.h"
#include "logistics_ui_guards.h"

void syncWeaponLoadout( LogisticsScreen* screen, ComponentListBox& box, mc2::czstring listKey )
{
	std::vector<std::string> items;
	std::vector<unsigned int> colors;
	for ( int i = 0; i < box.GetItemCount(); i++ )
	{
		aTextListItem* pItem = static_cast<aTextListItem*>(box.GetItem( i ));
		if ( pItem )
		{
			items.push_back( pItem->getText() );
			colors.push_back( static_cast<unsigned int>(pItem->getColor()) );
		}
	}
	screen->setDefsListItems( listKey, items );
	screen->setDefsListItemColors( listKey, colors );
}

//-------------------------------------------------------------------------------------------------
ComponentListBox::ComponentListBox()
{
	clickSFX = -1;
	highlightSFX = -1;
	disabledSFX = -1;
	helpID = IDS_HELP_WEAPONS;
}

ComponentListBox::~ComponentListBox()
{
	aListBox::destroy();
}

void ComponentListBox::setMech( LogisticsVariant* pMech )
{
	removeAllItems( true );

	if ( pMech )
	{
		LogisticsComponent* components[256];
		long componentCount = 256;

		pMech->getComponents( componentCount, components );

		setComponents( componentCount, components );
		
		// An installed sensor / ECM is already one of the components listed above.
		bool sensorInstalled = false;
		bool ecmInstalled = false;
		for ( long i = 0; i < componentCount; i++ )
		{
			sensorInstalled |= components[i]->getType() == COMPONENT_FORM_SENSOR;
			ecmInstalled |= components[i]->getType() == COMPONENT_FORM_ECM;
		}
		const auto extra = mc2::loadout_list::electronicsExtraLines( sensorInstalled, ecmInstalled,
			pMech->getSensorID(), pMech->getECM() );
		int sensor = extra.sensorId;
		int ECM = extra.ecmId;

		if ( sensor > 0 )
		{
			auto textItem = std::make_unique<aTextListItem>( IDS_SALVAGE_AREA_COMPONENTS );
			// EQUIP-ADD-UI-NAME-1 (S3): ADD-filled ids have no 32000-block
			// string; use the def DisplayName. Miss -> stock string id path.
			const char* addName = equipmentAddUiTextForStringId( 32000 + sensor );
			if ( addName )
				textItem->setText( addName );
			else
				textItem->setText( 32000 + sensor );
			textItem->setColor( mc2::logistics_ui::kEquipmentTextColor );
			textItem->setHelpID( IDS_HELP_COMP0 + sensor );
			AddItem( textItem.release() );
		}

		if ( ECM > 0 )
		{
			auto textItem = std::make_unique<aTextListItem>( IDS_SALVAGE_AREA_COMPONENTS );
			// EQUIP-ADD-UI-NAME-1 (S3): same DisplayName fallback as above.
			const char* addNameEcm = equipmentAddUiTextForStringId( 32000 + ECM );
			if ( addNameEcm )
				textItem->setText( addNameEcm );
			else
				textItem->setText( 32000 + ECM );
			textItem->setColor( mc2::logistics_ui::kEquipmentTextColor );
			textItem->setHelpID( IDS_HELP_COMP0 + ECM );
			AddItem( textItem.release() );
		}

	}
}

void ComponentListBox::setVehicle( LogisticsVehicle* pVeh )
{
	removeAllItems( true );

	if ( pVeh )
	{
		LogisticsComponent* components[256];
		long componentCount = 256;

		pVeh->getComponents( componentCount, components );

		setComponents( componentCount, components );	

	}
}


void ComponentListBox::setComponents( long componentCount, LogisticsComponent** components )
{
	struct Row
	{
		LogisticsComponent* component;
		uint32_t count;
	};
	static constexpr int kRangeClasses = 4;	// short, medium, long, no range (the shared table covers the first three)

	for ( int range = 0; range < kRangeClasses; ++range )
	{
		// equal components share a row, in the order they first appear
		std::vector<Row> rows;
		for ( long c = 0; c < componentCount; ++c )
		{
			if ( components[c]->getRangeType() != static_cast<LogisticsComponent::WEAPON_RANGE>(range) )
				continue;
			const auto row = std::ranges::find( rows, components[c], &Row::component );
			if ( row == rows.end() )
				rows.push_back( { components[c], 1 } );
			else
				++row->count;
		}

		const uint32_t rangeColor = range < 3 ? mc2::logistics_ui::kWeaponRangeColors[range]
			: mc2::logistics_ui::kEquipmentTextColor;
		for ( const auto& [component, count] : rows )
		{
			auto textItem = std::make_unique<aTextListItem>( IDS_SALVAGE_AREA_COMPONENTS );
			const std::string labeledName = mc2::logistics_ui::weaponRangePrefixedName( range, component->getName() );
			if ( !mc2::loadout_list::lineShowsCount( component->getType() == COMPONENT_FORM_JUMPJET,
				component->getType() == COMPONENT_FORM_SENSOR, component->getType() == COMPONENT_FORM_ECM ) )
				textItem->setText( labeledName );
			else
				textItem->setText( std::format( "{0:d}/{0:d} {1}", mc2::fmt::as_i32(count), labeledName ) );
			textItem->setColor( rangeColor );
			textItem->setHelpID( IDS_HELP_COMP0 + component->getID() );
			AddItem( textItem.release() );
		}
	}
}


//*************************************************************************************************
// end of file ( SimpleComponentListBox.cpp )
