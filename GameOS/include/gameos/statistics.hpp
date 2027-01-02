#pragma once
//===========================================================================//
// File:	 gameos/statistics.hpp
//
// Debugging and profiling API
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"
#include "debug.hpp"
#include "types.hpp"
#include "video.hpp"
#include "sound.hpp"
#include "localization.hpp"
#include "font.hpp"
#include "memory.hpp"
#include "input.hpp"
#include "time.hpp"
#include "registry.hpp"
#include "net_status.hpp"
#include "utility.hpp"
#include "render.hpp"
#include "textures.hpp"

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// *************************  Debugging/Profilling API  *********************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//
//
// Statistics API - adds variables to a list that can be graphed or watched during gameplay
//
//
enum gosType { gos_DWORD=1,gos_WORD,gos_BYTE,gos_int,gos_short,gos_char,gos_float,gos_double,gos_int64,gos_timedata,gos_cycledata };
///
// Flags used in AddStatistic
//
enum StatFlags
{
	Stat_AutoReset=1,				// After statistics read, zero memory variable
	Stat_Graph=2,					// Enable graphing of this variable
	Stat_1DP=4,						// Show one decimal place
	Stat_2DP=8,						// Show two decimal places
	Stat_3DP=16,					// Show three decimal places
	Stat_Total=32,					// Just display total - no minimum, maximum, average
	Stat_GraphMax=64,				// The graph has a fixed maximum, which is passed as the initial value
};
//
// Adds a value to the list of variables being watched each frame
//
// Name      is the name of the variable ("Frame Rate")
// TypeName  is the name of the type of variable ("Hz")
// Type      is how the varibles is stored
// Value     is a pointer to the value
// Flags	 One or more of the StatFlags listed above
//
// Each statistic added requires about 4K of space allocated (for graphing values)
//
// gos_timedata  - Value should point to an __int64, filled with the time a function takes using the GetCycles().
//					It will be displayed as a percentage of total frame time
// gos_cycledata - Values should point to an gos_CycleData structure, filled with the StartCycleTiming and EndCycleTiming apis.
//					It will be displayed as processor information. Eventually cycles, cache, bus etc..
//
//
void __stdcall AddStatistic( mc2::czstring Name, mc2::czstring TypeName, gosType Type, void* Value, DWORD Flags );
//
// This command adds text to the statistic display and can be used for blank lines (eg: " ") or titles (eg: "Ai Logic variables")
//
void __stdcall StatisticFormat( mc2::czstring String );




//
// Place a start and end Cycle timing around code to be optimized to display processor statistics in the debugger
//
void __stdcall StartCycleTiming( struct gos_CycleData* Time );
void __stdcall EndCycleTiming( struct gos_CycleData* Time );

//
// This API is only to be used with a 'gos_timedata' AddStatistic. When called will return the current time in cycles.
//
__int64 __stdcall GetCycles();

//
// Adds a menu item to the ^Break debugger.
//
// This allows games to enable or disable game features using the debugger.
//
// If no items have been added to this menu it will not appear. Otherwise the
// menu item will appear under the last drop down menu with the same title
// as the game. ie: Assassin.
//
// Name			is the name of the menu entry (if " " a blank line is added to the menu - blank lines at the bottom of a menu will all not be displayed)
// CheckMark	is a routine that should return true if the menu should have a check next to it (active)
// Activated	is a routine that is callled when the user select this menu item
// Greyed		is a routine that if it returns true the item will be greyed and will not be able to be selected
//
// Callback is a new paramater that will replace all the other routines (CheckMark,Activated and Greyed) if present
//
// It will be called with the name of the menu and a parameter requesting data. This 'MenuFunction' can be:
//
// Note, these enums may be expanded in the future, the application should return 0 to any other unknown Menu requests.
//
enum
{
	gosMenu_Name,			// The name of the menu should be returned ie: return (DWORD)"Tank Alpha";  (If 0 is returned the default name the menu was created with will be printed)
	gosMenu_CheckMark,		// True or False should be returned if the menu has a check mark next to it
	gosMenu_Greyed,			// True or False should be returned if the menu is greyed out
	gosMenu_Activated,		// This will be called when the menu is activated. If it returns true, the menu will stay open.
};
//
//
//
void __stdcall AddDebuggerMenuItem( mc2::czstring Name, bool(__stdcall *CheckMark)(), void(__stdcall *Activated)(), bool(__stdcall *Greyed)()=nullptr, DWORD(__stdcall *Callback)( mc2::czstring Name, DWORD MenuFunction)=nullptr );

//
// Deletes a debugger menu item
//
void __stdcall DelDebuggerMenuItem( mc2::czstring Name );

//
// This API can be used to query the status of the CheckMark, if the menu is Greyed or be used to trigger the menu as if the user had selected it.
//  Use the enum above to return gosMenu_CheckMark, gosMenu_Greyed or pass gosMenu_Activated and the menu will be activated.
//  This can be used to trigger GameOS menu functions for example CallDebuggerMenuItem("Debugger\\Frame graphs\\Background behind graphs",gosMenu_Activated) will put a background behind the framegraphs
//  if called with gosMenu_Name as the function it will return true or false if the menu exists. Other functions will be ignored if the menu does not exist.
//  Note Debugger\\, Rasterizer\\ and Libraries\\ must appear at the start of the name, but for application menu items, no app name is needed.
//
DWORD __stdcall CallDebuggerMenuItem( mc2::czstring Name, DWORD MenuFunction );














#pragma pack(pop)
