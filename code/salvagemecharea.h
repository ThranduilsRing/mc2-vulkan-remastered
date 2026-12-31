#ifndef SALVAGEMECHAREA_H
#define SALVAGEMECHAREA_H
/*************************************************************************************************\
SalvageMechArea.h			: Interface for the SalvageMechArea component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

//*************************************************************************************************
#include <memory>
#include"asystem.h"
#include"simplecomponentlistbox.h"
#include"attributemeter.h"
#include"logisticsscreen.h"
#include"simplecamera.h"

class aButton;
class MechIcon;
class Mover;
class ForceGroupIcon;
class BattleMech;
class LogisticsVariant;

/**************************************************************************************************
CLASS DESCRIPTION
SalvageMechArea:
**************************************************************************************************/
class SalvageMechArea : public LogisticsScreen
{
	public:

	static SalvageMechArea* instance;
	SalvageMechArea();
	virtual ~SalvageMechArea();

	void init( FitIniFile* file );
	void setMech( LogisticsVariant* pMech, long red, long green, long blue, ForceGroupIcon* vehicleIcon = nullptr );

	void forgetIcon( ForceGroupIcon* gone ) { if ( unitIcon == gone ) unitIcon = nullptr; }

	virtual void render(long xOffset, long yOffset);
	virtual void update();

	bool loadoutScrolls() const { return loadoutListBox.rowsScroll(); }

	protected:

	LogisticsVariant*		unit;
	ForceGroupIcon*		unitIcon = nullptr;	// vehicles/infantry: drawn instead of the 3D viewer
	long				paintRed = 0, paintGreen = 0, paintBlue = 0;	// paint of the shown wreck: part of the selection identity

	AttributeMeter		attributeMeters[3];
	ComponentListBox	loadoutListBox;
	SimpleCamera		mechCamera;

};


class SalvageMechScreen : public LogisticsScreen
{
public:
	
	SalvageMechScreen();
	virtual ~SalvageMechScreen();
	
	void init(FitIniFile* file);
	bool isDone();
	bool donePressed() { return bDone; }
	virtual void render();
	virtual void update();
	virtual int			handleMessage( unsigned long, unsigned long );

	void updateSalvage(); // put into inventory
	// One answer for the rows and the count that opens the screen (MissionResults): the variant of an eligible wreck that is not
	// hidden foot infantry, else null.
	static LogisticsVariant* vehicleRowVariant( class GroundVehicle* pVehicle );
	static long vehicleRowCount();
	void scrollListToEnd() { if ( salvageListBox.GetItemCount() > 0 ) salvageListBox.setScrollPos( static_cast<int>( salvageListBox.GetItemCount() * ( salvageListBox.GetItem( 0 )->height() + 5.f ) - salvageListBox.height() ) ); }	// RESULTS-CAPTURE-1 only: shows the rows below the fold

	bool				bDone;


private:

	void				toggleAllThatFits();

	aListBox			salvageListBox;
	aText				stockText;   // the vehicle stockpile line under the list
	bool				allFitsHover = false;

	SalvageMechArea		selMechArea;
	aAnimation			exitAnim;
	aAnimation			entryAnim;

	float				countDownTime;
	float				curCount;
	float				previousAmount;
	float				oldCBillsAmount;
};

class SalvageListItem : public aListItem
{
public:
	virtual void		render();
	virtual void		update();

	virtual ~SalvageListItem();

	static void			init( FitIniFile* file );
	virtual int			handleMessage( unsigned long message, unsigned long who );

	bool				isChecked();
	LogisticsVariant*	getMech(){ return pVariant; }
	bool				isVehicle() const { return isVehicleUnit; }
	bool				canTick() const { return pVariant != nullptr && checkButton != nullptr; }
	long				price() const { return static_cast<long>( costToSalvage ); }
	void				setTicked( bool on );

	SalvageListItem( Mover* pUnit, bool isMech );

private:
	static std::unique_ptr<aAnimButton>	templateCheckButton;
	static std::unique_ptr<aText>		mechNameText;
	static std::unique_ptr<aText>		variantNameText;
	static std::unique_ptr<aText>		weightText;
	static std::unique_ptr<aText>		costText;
	static std::unique_ptr<aObject>		cBillsIcon;
	static std::unique_ptr<aObject>		weightIcon;
	static GUI_RECT		iconRect;
	static GUI_RECT		rect;
	static std::unique_ptr<aAnimation>	s_pressedAnim;
	static std::unique_ptr<aAnimation>	s_highlightAnim;
	static std::unique_ptr<aAnimation>	s_normalAnim;

	aAnimation			pressedAnim;
	aAnimation			highlightAnim;
	aAnimation			normalAnim;

	int					salvageAmount = 0;
	float				costToSalvage = 0;
	ForceGroupIcon*		icon;
	bool				isVehicleUnit = false;	// ticked: received into the deployable inventory or the stockpile, never the mech bay as a mech
	LogisticsVariant*	pVariant;
	aAnimButton*		checkButton;

	DWORD               psRed;
	DWORD               psGreen;
	DWORD               psBlue;

	friend class SalvageMechScreen;


	
};




//*************************************************************************************************
#endif  // end of file ( SalvageMechArea.h )
