#include "layout_index.h"
#include "mc2fmt.h"
#include "userinput.h"
#define LogisticsPilotListBox_CPP
/*************************************************************************************************\
LogisticsPilotListBox.cpp			: Implementation of the LogisticsPilotListBox component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"logisticspilotlistbox.h"
#include "../mclib/texture_assets.h"
#include"logisticspilot.h"
#include "icon_registry.h"
#include "../res/strings.res.h"
#include"pilotreadyscreen.h"
#include"mc2str.h"
#include "../GameOS/gameos/input_capture_policy.h"
#include <algorithm>
#include <string_view>

std::unique_ptr<LogisticsPilotListBoxItem> LogisticsPilotListBoxItem::s_templateItem = nullptr;

LogisticsPilotListBox::LogisticsPilotListBox( )
{
	skipAmount = 5;
}

LogisticsPilotListBox::~LogisticsPilotListBox()
{
	LogisticsPilotListBoxItem::s_templateItem.reset();
	LogisticsPilotListBoxItem::s_templateItem = nullptr;

	aListBox::destroy();
}

void LogisticsPilotListBox::update()
{
	aListBox::update();

	for ( int i = 0; i < itemCount; i++ )
	{
		if ( (static_cast<LogisticsPilotListBoxItem*>(items[i]))->getPilot() &&
			(static_cast<LogisticsPilotListBoxItem*>(items[i]))->getPilot()->isUsed() )
		{
			RemoveItem( items[i], true );
			i--;
		}
	}

}

//-------------------------------------------------------------------------------------------------

LogisticsPilotListBoxItem::~LogisticsPilotListBoxItem()
{
	removeAllChildren( 0 );
}




LogisticsPilotListBoxItem::LogisticsPilotListBoxItem( LogisticsPilot* pNewPilot )
{
	pPilot = pNewPilot;

	state = ENABLED;
	if ( !s_templateItem )
		return;

	aObject::init( 0,0, s_templateItem->outline.width(), s_templateItem->outline.height() );

	outline = s_templateItem->outline;
	line = s_templateItem->line;
	pilotOutline = s_templateItem->pilotOutline;
	nameText = s_templateItem->nameText;
	rankText = s_templateItem->rankText;
	rankIcon = s_templateItem->rankIcon;
	icon = s_templateItem->icon;

	pChildAnimations = s_templateItem->pChildAnimations;
	std::ranges::copy( s_templateItem->animations, animations );

	addChild( &nameText );
	addChild( &rankText );
	addChild( &icon );
	addChild( &rankIcon );
	addChild( &outline );
	addChild( &line );
	addChild( &pilotOutline );

	nameText.setText( mc2::str::ascii_upper( pPilot->getName() ) );

	//ACE not continguous with other ranks.  Added too late!
	const long rankId = pPilot->getRank() != 4 ? pPilot->getRank() + IDS_GREEN : IDS_ACE;
	const std::string rankWord = cLoadString(rankId, 128);
	char secondLine[160];
	mc2::fmt::to_buf(secondLine, "{}  Gunnery {:d}  Piloting {:d}",
		rankWord.c_str(), mc2::fmt::as_i32(static_cast<long>(pPilot->getGunnery())),
		mc2::fmt::as_i32(static_cast<long>(pPilot->getPiloting())));
	rankText.setText(secondLine);
	rankText.alignment = 0;
	rankText.moveTo(32, 17);
	rankText.resize(154, 12);

	int rank = pPilot->getRank();
	// PILOT-ICON-UV: the rank-insignia UVs are PIXEL coords (rank*15 @ y96) normalized by the
	// icon's fileWidth/Height. The fit's authored size can disagree with the actual resolved
	// atlas (e.g. fit=256 but base mcl_pr_pilotskillicons.tga is 128) -> insignia sampled at
	// the wrong scale. Derive the divisor from the real texture (mirrors the mech-icon fix).
	{
		DWORD aw = 0, ah = 0;
		if ( mc2::textures::ready() &&
		     mc2::textures::logicalSize( rankIcon.getTextureHandle(), aw, ah ) )
		{
			if ( aw > 0 ) rankIcon.setFileWidth( static_cast<float>(aw) );
			if ( ah > 0 ) rankIcon.setFileHeight( static_cast<float>(ah) );
		}
	}
	rankIcon.setUVs( rank * 15, 96, rank * 15 + 15, 96 + 15 );
	
	LogisticsPilotListBox::makeUVs( pPilot, icon );


	
	
}
void LogisticsPilotListBoxItem::init( FitIniFile* file )
{
	if ( !s_templateItem )
		s_templateItem = std::make_unique<LogisticsPilotListBoxItem>( nullptr );

	s_templateItem->nameText.init( file, "Text0" );
	setAnimation( *file, 0 );

	s_templateItem->rankText.init( file, "Text1" );
	setAnimation( *file, 1 );

	s_templateItem->icon.init( file, "Static0" );
	setAnimation( *file, 2 );

	s_templateItem->rankIcon.init( file, "Static1" );
	setAnimation( *file, 3 );

	s_templateItem->animations[0].init( file, "Animation0" );
	s_templateItem->animations[1].init( file, "Animation1" );
	s_templateItem->animations[2].init( file, "Animation2" );

	s_templateItem->outline.init( file, "Rect0" );
	setAnimation( *file, 4 );

	s_templateItem->line.init( file, "Rect2" );
	setAnimation( *file, 6 );

	s_templateItem->pilotOutline.init( file, "Rect1" );
	setAnimation( *file, 5 );
}

void LogisticsPilotListBoxItem::setAnimation( FitIniFile& file, int whichOne )
{
	int& animation = s_templateItem->pChildAnimations[whichOne];
	animation = -1;

	char animationText[64];
	if ( NO_ERR != file.readIdString( "Animation", animationText, 63 ) )
		return;

	// only the first digit counts
	const std::string_view text = animationText;
	if ( const auto digit = text.find_first_of( "0123456789" ); digit != text.npos )
	{
		const long parsed = text[digit] - '0';
		const long count = sizeof(s_templateItem->animations) / sizeof(s_templateItem->animations[0]);
		animation = mc2::layout::animIndexOrNone(parsed, count);
		if (animation == -1)
			mc2::fmt::print_err("[LAYOUT_ANIMATION] file={} Animation{} outside count={}\n",
				mc2::fmt::safe(file.getFilename()), parsed, count);
	}
}

void LogisticsPilotListBoxItem::render()
{

	for ( int i = 0; i < this->pNumberOfChildren; i++ )
	{
		const int group = pChildAnimations[i];
		const uint32_t color = group == -1 ? 0xffffffff : animations[group].getCurrentColor( static_cast<aAnimGroup::STATE>(state) );
		pChildren[i]->setColor( color, true );
		pChildren[i]->render();
	}
		

/*	long newColor = animations[pChildAnimations[4]].getCurrentColor( (aAnimGroup::STATE)state );		
	outline.setColor(newColor);
	outline.render( location[0].x, location[0].y );

	
	newColor = animations[pChildAnimations[5]].getCurrentColor( (aAnimGroup::STATE)state );
	line.setColor( newColor );
	line.render( location[0].x, location[0].y );*/
	

}

void LogisticsPilotListBoxItem::update()
{
	bool isInside = pointInside( userInput->getMouseX(), userInput->getMouseY() );

	for (auto & animation : animations)
		animation.update();

	if ( state == aListItem::SELECTED ) 
	{
		if ( animations[0].getState() != aAnimGroup::PRESSED )
		{
			for (auto & animation : animations)
				animation.setState( aAnimGroup::PRESSED );
		}

		if ( userInput->isLeftDoubleClick() && isInside )
		{
			PilotReadyScreen::instance()->setPilot( pPilot );
			PilotReadyScreen::instance()->addSelectedPilot( );
		}
		if ( userInput->isLeftClick() && isInside )
			PilotReadyScreen::instance()->setPilot( pPilot );
		
		if ( input::capture::startsWidgetDrag(userInput->isLeftDrag(),
			pointInside(userInput->getMouseDragX(), userInput->getMouseDragY())
			&& !PilotReadyScreen::instance()->pointerOnHirePanel( static_cast<float>( userInput->getMouseDragX() ), static_cast<float>( userInput->getMouseDragY() ) )) )
		{
			PilotReadyScreen::instance()->beginDrag( pPilot );
			icon.setColor( 0x7f000000 );
		}
		else if ( !userInput->isLeftDrag() )
		{
			icon.setColor( 0xffffffff );
		}
	}
	else if ( state == aListItem::HIGHLITE )
	{
		if ( animations[0].getState() != aAnimGroup::HIGHLIGHT )
		{
			for (auto & animation : animations)
				animation.setState( aAnimGroup::HIGHLIGHT );
		}
	}
	else
	{
		if ( animations[0].getState() != aAnimGroup::NORMAL )
		{
			for (auto & animation : animations)
				animation.setState( aAnimGroup::NORMAL );
		}
	}

	aObject::update();
}


void LogisticsPilotListBox::makeUVs( LogisticsPilot* pPilot, aObject& icon )
{
	icon = LogisticsPilotListBoxItem::s_templateItem->icon;
	// One image per pilot from the manifest; an unmapped pilot draws the default portrait (logged once), never a guessed cell.
	if ( !unit_icons::applyPilotPortrait( icon, pPilot->getFileName() ) )
		icon.setUVs( 0, 0, 0, 0 );
}

long LogisticsPilotListBox::AddItem( std::unique_ptr<aListItem> pNewItem )
{
	scrollBar->setOrange();
	LogisticsPilotListBoxItem* pItem = dynamic_cast<LogisticsPilotListBoxItem*>(pNewItem.get());

	if ( pItem )
	{
		// Size the viewport to whole rows (height plus the spacing between rows) before the scroll range is computed.
		const long pitch = static_cast<long>( pItem->height() ) + getSpaceBetweenItems();
		if ( !itemCount && pitch > 0 && height() >= pitch )
			resize( static_cast<long>( width() ), static_cast<long>( height() ) / pitch * pitch );

		LogisticsPilot* pPilot = pItem->getPilot();
		for ( int i = 0; i < itemCount; i++ )
		{
				
			LogisticsPilotListBoxItem* pTmpItem = dynamic_cast<LogisticsPilotListBoxItem*>(items[i]);
			if ( pTmpItem )
			{

				// do not put in twice.
				if ( pPilot == pTmpItem->getPilot() )
				{
					return -1;
				}

				if ( pPilot->getRank() > pTmpItem->getPilot()->getRank() )
				{
					return InsertItem( pNewItem.release(), i );
				}
				else if ( pPilot->getRank() == pTmpItem->getPilot()->getRank() )
				{
					if ( pPilot->getGunnery() > pTmpItem->getPilot()->getGunnery() )
					{
						return InsertItem( pNewItem.release(), i );
					}
					else if ( pPilot->getGunnery() == pTmpItem->getPilot()->getGunnery() &&
						// the order of pilots equal in rank and gunnery: name, ignoring ASCII case, then raw bytes
						mc2::str::ci_total_less{}( pPilot->getName(), pTmpItem->getPilot()->getName() ) )
					{
						return InsertItem( pNewItem.release(), i );
					}
				}
			}

		} 
	}

	// if we got here
	return aListBox::AddItem( std::move(pNewItem) );

}

void LogisticsPilotListBox::removePilot( LogisticsPilot* pPilot )
{

	for ( int i = 0; i < itemCount;i++ )
	{
		LogisticsPilotListBoxItem* pItem = dynamic_cast<LogisticsPilotListBoxItem*>(items[i]);
		if ( pItem && pItem->getPilot() == pPilot )
		{
			RemoveItem( pItem, true );
			return;
		}
	}
}

//*************************************************************************************************
// end of file ( LogisticsPilotListBox.cpp )
