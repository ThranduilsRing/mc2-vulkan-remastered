#ifndef MECHBAYSCREEN_H
#define MECHBAYSCREEN_H

/*************************************************************************************************\
MechBayScreen.h : Header file for mech selection
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include <memory>
#include"logisticsscreen.h"
#include"attributemeter.h"
#include"mechlistbox.h"
#include"simplecomponentlistbox.h"


class LogisticsMech;
class LogisticsMechIcon;
class SimpleCamera;

inline constexpr int ICON_COUNT = 12;
inline constexpr int ICON_COUNT_X = 4;
inline constexpr int ICON_COUNT_Y = 3;


inline constexpr int MB_MSG_NEXT = 50;
inline constexpr int MB_MSG_PREV = 51;
inline constexpr int MB_MSG_ADD = 52;
inline constexpr int MB_MSG_REMOVE = 53;
inline constexpr int MB_MSG_BUY = 54;
inline constexpr int MB_MSG_CHANGE_LOADOUT = 55;
inline constexpr int MB_MSG_BUY_SELL = 56;
inline constexpr int MB_MSG_MAINMENU = 57;
inline constexpr int MB_MSG_RULES = 58;	// legacyId of the defs-only RULES button in the title bar (opens the Game Rules dialog)
inline constexpr int MB_MSG_BUY_WEIGHT = 59;	// defs-only button (no legacy aButton)
inline constexpr int MB_MSG_STRIP_ARMOR = 60;	// mech lab defs-only buttons (owner 11-28 lab mockup, location view)
inline constexpr int MB_MSG_MAX_ARMOR = 61;
inline constexpr int MB_MSG_STRIP_WEAPONS = 62;
inline constexpr int MB_MSG_REFUND_WEIGHT = 63;	// defs-only button under the gauge: undo this mission's drop-weight purchases


class MechBayScreen : public LogisticsScreen
{

public:

	static MechBayScreen* instance(){ return s_instance; }
	MechBayScreen();
	virtual ~MechBayScreen();

	void init(FitIniFile* file);
	virtual void render(int xOffset, int yOffset);
	virtual void update();
	void updateDifficulty();
	virtual void begin();
	virtual void end();
	
	virtual int			handleMessage( unsigned long, unsigned long );
	void setMech( LogisticsMech* pMech, bool bCommandFromLB = true );	
	void beginDrag( LogisticsMech* pMech );

	
private:

	LogisticsMech*		pCurMech;
	LogisticsMech*		pDragMech;
	std::unique_ptr<LogisticsMechIcon[]>	pIcons;
	aObject				dragIcon;
	bool				dragLeft;
	bool				classicStyle = false;		// stock bay layout (the LOCATIONS/CLASSIC switch; option MechBayExperimental)
	bool				styleReloadPending = false;
	std::string			fitPath;
	void				reloadStyle();
	bool				noticeOpen = false;	// the load notice (mechs restored with changes) is up over the bay
	bool				rulesOpen = false;	// the Game Rules dialog is up over the bay (rules stay editable between missions)
	long				forceGroupCount;

	AttributeMeter		attributeMeters[3];
	MechListBox			mechListBox;
	aListBox			componentListBox;
	aObject				dropWeightMeter;
	aText				difficultyText;   // lance strength against the mission (code/difficulty_estimate.h)
	aAnimation			addWeightAnim;
	long				addWeightAmount;
	aAnimation			removeWeightAnim;
	long				removeWeightAmount;

	float				weightCenterX;
	float				weightCenterY;
	float				weightRadiusX;
	float				weightRadiusY;
	long				weightStartColor;
	long				weightEndColor;

	static	MechBayScreen*	s_instance;

	std::unique_ptr<SimpleCamera>		mechCamera;
	ComponentListBox	loadoutListBox;

	void removeSelectedMech();
	void addSelectedMech();
	
	void drawWeightMeter(long xOffset, long yOffset);
	void reinitMechs();


	MechBayScreen( const MechBayScreen& );
	MechBayScreen& operator=( const MechBayScreen& );

	void				unselectDeploymentTeam();
	bool				selectFirstFGItem();
	bool				selectFirstViableLBMech();
	LogisticsMech*		getFGSelMech();




};

#endif