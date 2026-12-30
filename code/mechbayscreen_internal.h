// Shared surface of the mechbayscreen.cpp translation units (mechbayscreen.cpp, mechbayscreen_{update,mechs}.cpp).
//
// mechbayscreen.cpp keeps construction, init, begin and render; the per-frame update and message handling, and the
// mech selection / drag / loadout handling are split out (see DOC in each piece).
#ifndef MECHBAYSCREEN_INTERNAL_H
#define MECHBAYSCREEN_INTERNAL_H

#include"mechbayscreen.h"
#include "difficulty_estimate.h"
#include"logisticsmech.h"
#include"logisticsdata.h"
#include"logisticsmechicon.h"
#include "../res/strings.res.h"
#include"simplecamera.h"
#include"platform_windows.h"
#include"gamesound.h"
#include"multplyr.h"
#include"chatwindow.h"
#include"prefs.h"
#include"../GuiRuntime/GuiRuntime.h"
#include "Gates/gate.h"
#include "gamerulesdialog.h"
#include "logisticsdialog.h"
#include "net/runtime.h"
#include "../Gates/render_options.h"
#include "logistics_blank_rects.h"


// Globals defined in mechbayscreen.cpp (or elsewhere in the engine) that the split pieces share.

inline const char* mechBayEmptyTeamHint( LogisticsData* data )
{
	auto inventory = data->getInventory();
	for ( auto& mech : inventory )
		if ( !mech->getForceGroup() )
			return "Add a 'Mech to your team";
	return "Buy a 'Mech first";
}

#endif // MECHBAYSCREEN_INTERNAL_H
