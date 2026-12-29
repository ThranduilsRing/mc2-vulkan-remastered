#define LOGISTICSMECHDISPLAY_CPP
/*************************************************************************************************\
LogisticsMechDisplay.cpp			: Implementation of the LogisticsMechDisplay component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"logisticsmechdisplay.h"
#include"logisticsmech.h"
#include"mclib.h"
#include "../res/strings.res.h"
#include"prefs.h"
#include "mc2fmt.h"
#include "mc2str.h"
#include "mc2_czstring.h"
#include "bounded_text.h"
#include "logistics_ui_guards.h"

LogisticsMechDisplay::LogisticsMechDisplay(  )
{
	pCurMech = nullptr;

	helpTextArrayID = 7;
}

//-------------------------------------------------------------------------------------------------


//-------------------------------------------------------------------------------------------------


//-------------------------------------------------------------------------------------------------

void LogisticsMechDisplay::update()
{
	componentListBox.update();
	LogisticsScreen::update();


	mechCamera.update();


}

//-------------------------------------------------------------------------------------------------
LogisticsMechDisplay::~LogisticsMechDisplay()
{

}

//-------------------------------------------------------------------------------------------------

void LogisticsMechDisplay::render(int xOffset, int yOffset)
{

	componentListBox.move(xOffset, yOffset);
	componentListBox.render();
	componentListBox.move(-xOffset, -yOffset);

	if ( xOffset == 0 && yOffset == 0 ) // don't draw until we're done animating in or out
	{
		// PREVIEW-FBO-FIXED-800x600-1: mcl_mechinfo.fit has a real placement rect
		// for this ("game.mcl_mechinfo.rect.rect_to_fit_mech_animation_into"), so
		// render offscreen (fixed 800x600, matches this class's existing
		// mechCamera.init()/bounds[] math unchanged) and composite there via
		// ImGui, same technique as Mechlopedia/Mech Bay. Shared by
		// mechpurchasescreen.cpp and pilotreadyscreen.cpp (both embed this class).
		mechCamera.setPreviewOffscreen( true );
		mechCamera.render();
		float px = 0, py = 0, pw = 0, ph = 0;
		if ( getDefsElementScreenRect( "game.mcl_mechinfo.rect.rect_to_fit_mech_animation_into", px, py, pw, ph ) )
			mechCamera.drawPreviewToPanel( px, py, pw, ph );
	}

	// DEFS-METER-BRIDGE-1: armor/speed/jump stat bars on the ImGui layer — the
	// raw gos draws were buried under the defs page (legend icons + numbers
	// rendered but the bar fills didn't).
	aObject::beginGuiBridgeCanvas();
	for (auto & attributeMeter : attributeMeters)
	{
		attributeMeter.render( xOffset, yOffset );
	}
	aObject::endGuiBridge();
	
	LogisticsScreen::render( xOffset, yOffset );




}

//-------------------------------------------------------------------------------------------------


int	LogisticsMechDisplay::init( )
{
	FitIniFile file;
	FullPathFileName path;
	path.init( artPath, "mcl_mechinfo", ".fit" );
	if ( NO_ERR !=  file.open( path ) )
	{
		Assert( 0, 0, "Couldn't open mcl_mechinfo.fit" );
		return 0;
	}

	setLayoutNeeds( { "mcl_mechinfo.fit", 11, 17, 0, 0, 8, false } ); // stock element counts; see LayoutNeeds
	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button" );
	
	mechCamera.init( rects[1].left(), rects[2].top(),
			rects[2].left(), rects[2].bottom() );

	char blockName[64];
	for ( int i = 0; i < 3; i++ )
	{
		mc2::fmt::to_buf(blockName, "AttributeMeter{:d}", mc2::fmt::as_i32(i));
		attributeMeters[i].init( &file, blockName );
	}

	
	componentListBox.init( rects[0].left(), rects[0].top(),
		rects[0].width(), rects[0].height() );


	return 1;


}

//-------------------------------------------------------------------------------------------------

void LogisticsMechDisplay::setReferenceMech( const LogisticsMech* pMech )
{
	if ( pMech == pReferenceMech )
		return;
	pReferenceMech = pMech;
	if ( pCurMech )
		updateStatTexts();
}

void LogisticsMechDisplay::updateStatTexts()
{
	if ( !pCurMech )
		return;

	char text[64];
	char tmpStr[64];
	cLoadString( IDS_MB_MECH_WEIGHT, tmpStr, 63 );
	mc2::text::formatTruncated( text, tmpStr, pCurMech->getMaxWeight(), pCurMech->getMechClass().c_str() );
	textObjects[3].setText( text );
	setDefsElementText( "game.mcl_mechinfo.text.for_mech_weight", text );

	uint32_t tmpColor = 0xff000000;
	int rangeID = pCurMech->getVariant()->getOptimalRangeString( tmpColor );
	textObjects[2].setText( rangeID );
	textObjects[2].setColor( tmpColor );
	char rangeBuf[128];
	cLoadString( rangeID, rangeBuf, sizeof( rangeBuf ) - 1 );
	setDefsElementText( "game.mcl_mechinfo.text.for_mech_range", rangeBuf );

	const int armor = static_cast<int>( pCurMech->getArmor() );
	const int speed = pCurMech->getDisplaySpeed().value_or(-1);
	std::string armorText = std::to_string( armor );
	std::string speedText = std::to_string( speed );
	std::string armorDiff, speedDiff;
	if ( pReferenceMech )
	{
		const int referenceArmor = static_cast<int>( pReferenceMech->getArmor() );
		armorDiff = "ARMOR " + mc2::logistics_ui::statDifference( armor, referenceArmor );
		const int referenceSpeed = pReferenceMech->getDisplaySpeed().value_or(-1);
		if ( speed >= 0 && referenceSpeed >= 0 )
			speedDiff = "SPEED " + mc2::logistics_ui::statDifference( speed, referenceSpeed );
	}
	// New comparison boxes beside the detail panel; a layout without them keeps a compact suffix on the value.
	const bool armorDiffElement = setDefsElementText( "game.mcl_mechinfo.text.for_mech_armor_vs_owned", armorDiff );
	if ( armorDiffElement )
		setDefsElementVisible( "game.mcl_mechinfo.text.for_mech_armor_vs_owned", !armorDiff.empty() );
	else if ( pReferenceMech )
		armorText += " " + mc2::logistics_ui::statDifference( armor, static_cast<int>( pReferenceMech->getArmor() ) );
	const bool speedDiffElement = setDefsElementText( "game.mcl_mechinfo.text.for_mech_speed_vs_owned", speedDiff );
	if ( speedDiffElement )
		setDefsElementVisible( "game.mcl_mechinfo.text.for_mech_speed_vs_owned", !speedDiff.empty() );
	else if ( pReferenceMech && speed >= 0 )
	{
		const int referenceSpeed = pReferenceMech->getDisplaySpeed().value_or(-1);
		if ( referenceSpeed >= 0 )
			speedText += " " + mc2::logistics_ui::statDifference( speed, referenceSpeed );
	}
	textObjects[4].setText( armorText.c_str() );
	setDefsElementText( "game.mcl_mechinfo.text.for_mech_armor", armorText.c_str() );
	textObjects[5].setText( speedText.c_str() );
	setDefsElementText( "game.mcl_mechinfo.text.for_mech_speed", speedText.c_str() );

	mc2::fmt::to_buf(text, "{:d}", mc2::fmt::as_i32(pCurMech->getJumpRange() * 25));
	textObjects[6].setText( text );
	setDefsElementText( "game.mcl_mechinfo.text.for_mech_jump_range", text );

	attributeMeters[0].setValue( pCurMech->getArmor()/MAX_ARMOR_RANGE);
	attributeMeters[1].setValue( pCurMech->getSpeed()/MAX_SPEED_RANGE);
	attributeMeters[2].setValue( pCurMech->getJumpRange() * 25 / MAX_JUMP_RANGE);
}

void LogisticsMechDisplay::setMech( LogisticsMech* pMech, bool bFromLB )
{
		if ( pMech != pCurMech )
		{
			pCurMech = pMech;
			if ( pCurMech )
			{
			// Both names are text: the chassis name through the shared resolver, the variant from the file.
			const std::string chassisName = pCurMech->getChassisDisplayName();
			textObjects[0].setText( chassisName.c_str() );
			textObjects[1].setText( pCurMech->getName() );
			setDefsElementText( "game.mcl_mechinfo.text.mech_info_name_header_above_mech_animation", chassisName.c_str() );
				setDefsElementText( "game.mcl_mechinfo.text.variant_name_header_above_weapon_rect", pCurMech->getName().c_str() );

				updateStatTexts();

				const auto* chassis = pMech->getVariant()->getChassis();
				if (chassis->isVehicle() && !chassis->getPackage())
					mechCamera.setVehicle(mc2::str::file_stem(pMech->getFileName()).c_str(), prefs.baseColor, prefs.highlightColor, prefs.highlightColor);
				else
					mechCamera.setMech(mc2::str::file_stem(pMech->getFileName()).c_str(), prefs.baseColor, prefs.highlightColor, prefs.highlightColor);
				mechCamera.setScale( pMech->getVariant()->getChassis()->getScale() );
				if ( mechCamera.hasObject() )
					mechCamera.setFramedPose( 0.9f, -35.f, 15.f );	// the mech bay's fit-to-panel framing: any chassis is centred, never clipped

				componentListBox.setMech( pCurMech->getVariant() );
				syncWeaponLoadout( this, componentListBox, "game.mcl_mechinfo.list.loadout" );

			}
			else
			{
				for ( int i = 0; i < 6; i++ )
					textObjects[i].setText( "" );
				setDefsElementText( "game.mcl_mechinfo.text.mech_info_name_header_above_mech_animation", "" );
				setDefsElementText( "game.mcl_mechinfo.text.variant_name_header_above_weapon_rect", "" );
				setDefsElementText( "game.mcl_mechinfo.text.for_mech_range", "" );
				setDefsElementText( "game.mcl_mechinfo.text.for_mech_weight", "" );
				setDefsElementText( "game.mcl_mechinfo.text.for_mech_armor", "" );
				setDefsElementText( "game.mcl_mechinfo.text.for_mech_speed", "" );
				setDefsElementText( "game.mcl_mechinfo.text.for_mech_jump_range", "" );
				setDefsElementText( "game.mcl_mechinfo.text.for_mech_armor_vs_owned", "" );
				setDefsElementText( "game.mcl_mechinfo.text.for_mech_speed_vs_owned", "" );
				setDefsElementVisible( "game.mcl_mechinfo.text.for_mech_armor_vs_owned", false );
				setDefsElementVisible( "game.mcl_mechinfo.text.for_mech_speed_vs_owned", false );

				attributeMeters[0].setValue( 0 );
				attributeMeters[1].setValue( 0 );
				attributeMeters[2].setValue( 0 );

				componentListBox.setMech( nullptr );
				syncWeaponLoadout( this, componentListBox, "game.mcl_mechinfo.list.loadout" );
				mechCamera.setMech( nullptr );
			}
		}
}


//*************************************************************************************************
// end of file ( LogisticsMechDisplay.cpp )
