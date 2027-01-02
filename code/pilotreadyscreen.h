#ifndef PILOTREADYSCREEN_H
#define PILOTREADYSCREEN_H
#include <memory>
#include <vector>

/*************************************************************************************************\
PilotReadyScreen.h : Header file for pilot selection
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"logisticsscreen.h"
#include"attributemeter.h"
#include"aanim.h"
#include"logisticspilotlistbox.h"
#include"logisticsmechdisplay.h"

class LogisticsPilot;
class LogisticsMechIcon;

class PilotReadyScreen : public LogisticsScreen
{

public:

	static PilotReadyScreen* instance(){ return s_instance; }
	PilotReadyScreen();
	virtual ~PilotReadyScreen();

	void init(FitIniFile* file);
	virtual void render(int xOffset, int yOffset);
	virtual void update();
	virtual int			handleMessage( unsigned long, unsigned long );
	
	void beginDrag( LogisticsPilot* pPilot );

	virtual void begin();
	virtual void end();

	void setPilot( LogisticsPilot* pPilot );
	void setMech( LogisticsMech* pMech );
	void addSelectedPilot();
	bool pointerOnHirePanel( float logicalX, float logicalY ) const;   // a point in the 800x600 canvas lies on the open HIRE PILOTS panel
	bool uiMapPointTaken( float x, float y ) const override { return pointerOnHirePanel( x, y ); }


private:

	LogisticsPilot*		pCurPilot;
	LogisticsPilot*		pDragPilot;
	std::unique_ptr<LogisticsMechIcon[]>	pIcons;
	aObject				dragIcon;
	bool				dragLeft;
	long				forceGroupCount;

	aObject				specialtySkillIcons[4];
	GUI_RECT			skillLocations[4];
	aObject				skillIcons[4];
	aObject				medalIcons[16];
	GUI_RECT			medalLocations[16];

	AttributeMeter		attributeMeters[2];
	LogisticsPilotListBox	pilotListBox;
	LogisticsMechDisplay	mechDisplay;
	bool					mechSelected;

	aObject				rankIcons[5];

	static	PilotReadyScreen*	s_instance;


	void removeSelectedPilot();
	
	void putBackPilot( LogisticsPilot* pPilot );
	void endDrag( LogisticsMechIcon* pIcon  );
	
	PilotReadyScreen( const PilotReadyScreen& );
	PilotReadyScreen& operator=( const PilotReadyScreen& );

	float				launchFadeTime;

	// MCO pilot hiring: a button under the title strip opens a list of the pool pilots with their hire cost; campaigns that do not declare it never see either.
	bool				hireOpen = false;
	bool				leftPressOnHirePanel = false;
	int					hirePage = 0;
	struct HireHit { float x = 0, y = 0, w = 0, h = 0; LogisticsPilot* pilot = nullptr; int kind = 0; };   // kind 0 row, 1 open button, 3 previous page, 4 next page
	std::vector<HireHit> hireHits;
	void				drawHirePanel();
	bool				updateHirePanel();   // true when the click was taken



};

#endif