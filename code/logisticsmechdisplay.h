#ifndef LOGISTICSMECHDISPLAY_H
#define LOGISTICSMECHDISPLAY_H
/*************************************************************************************************\
LogisticsMechDisplay.h			: Interface for the LogisticsMechDisplay component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#ifndef LOGISTICSSCREEN_H
#include"logisticsscreen.h"
#endif

#ifndef SIMPLECAMERA_H
#include"simplecamera.h"
#endif

#ifndef ATTRIBUTEMETER_H
#include"attributemeter.h"
#endif

#ifndef SIMPLECOMPONENTLISTBOX_H
#include"simplecomponentlistbox.h"
#endif

class LogisticsMech;


//*************************************************************************************************

/**************************************************************************************************
CLASS DESCRIPTION
LogisticsMechDisplay:
**************************************************************************************************/
class LogisticsVariant;

class LogisticsMechDisplay : public LogisticsScreen
{
	public:

		LogisticsMechDisplay();

		virtual ~LogisticsMechDisplay();

		virtual void		update();
		virtual void		render(int xOffset, int yOffset);
		int					init( );
		void				setMech( LogisticsMech* pMech, bool bFromLB = 0 );
		// The owned variant whose armour and speed the shown values are compared with (nullptr: no comparison).
		void				setCompareVariant( const LogisticsVariant* pVariant );

private:
		LogisticsMech*		pCurMech;
		const LogisticsVariant*	pCompareVariant = nullptr;
		void				showArmorAndSpeed();
		AttributeMeter		attributeMeters[3];
		SimpleCamera		mechCamera;
		ComponentListBox	componentListBox;


};


//*************************************************************************************************
#endif  // end of file ( LogisticsMechDisplay.h )
