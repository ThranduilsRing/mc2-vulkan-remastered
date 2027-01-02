#pragma once
//===========================================================================//
// File:	 gameos/localization.hpp
//
// Localization API
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"
#include "debug.hpp"
#include "types.hpp"
#include "video.hpp"
#include "sound.hpp"

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// *************************	 LOCALIZATION API	 ***************************//
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////


////////////////////////////////////////////////////////////////////////////////////////////////////////
// struct gosIME_Appearance
// This structure is used to control appearance of IME UI.
//
// symbolColor(*):				RGB Color of symbol.
//								If no symbol color is specified, the Henkan-kyu is grey when inactive and a rainbow sphere when active
// symbolColorText(*):			RGB Color of text in the symbol
// symbolHeight:				the size (in pixels) of the IME symbol
// symbolTranslucence:			the translucency level of the IME symbol	(0-255 from invisible to opaque)
// symbolPlacement:				where the symbol is placed on the screen:
//
//    0 - to the right or left of the current print margins, centered vertically top to bottom (default)
//    1 - the upper left corner of the screen
//    2 - the upper right corner of the screen
//    3 - the lower right corner of the screen
//    4 - the lower left corner of the screen
//
// candColorBase:				RGB background color of the candidate list
// candColorBorder:				RGB border & highlight color of the candidate list
// candColorText:				RGB the text color of the candidate list
//								If it's 0, the selected text color at last gos_PositionIME() call is used
//
// compColorInput(*):			RGB Color for background of character currently being entered by the user
// compColorTargetConv(*):		RGB Color for background of portion of composition currently being converted
// compColorConverted(*):		RGB Color for background for converted portion of composition string
// compColorTargetNotConv(*):	RGB Color for background for unconverted portion of composition string
// compColorInputErr(*):		RGB Color for background for erroneous portion of composition string
// compTranslucence:			The translucency of composition string (0-255 from invisible to opaque)
// compColorText:				RGB Color for the string (effective only in level 2)
//								If it's 0, the selected text color at last gos_PositionIME() call is used
// (* - transparency value is ignored )
//
struct _gosIME_Appearance
{
	// symbol (Henkan-kyu)
	DWORD			symbolColor;
	DWORD			symbolColorText;
	BYTE			symbolHeight;
	BYTE			symbolTranslucence;
	BYTE			symbolPlacement;

	// candidate list
	DWORD			candColorBase;
	DWORD			candColorBorder;
	DWORD			candColorText;

	// composition string
	DWORD			compColorInput;
	DWORD			compColorTargetConv;
	DWORD			compColorConverted;
	DWORD			compColorTargetNotConv;
	DWORD			compColorInputErr;
	BYTE			compTranslucence;
	DWORD			compColorText;
}; using gosIME_Appearance = _gosIME_Appearance;

//
// Opens a DLL and returns a handle
//
HSTRRES __stdcall gos_OpenResourceDLL( mc2::czstring FileName, const char** strings, int num);

//
// Use to close a resource DLL
//
void __stdcall gos_CloseResourceDLL(HSTRRES Handle);

//
// Returns a string from a resource (or a place holder if string not defined)
//
// This returns a pointer to an internal GameOS 4K buffer. It is only valid until the next call to gos_GetResourceString
//
const char* __stdcall gos_GetResourceString(HSTRRES Handle, DWORD Id );


//
// If the user's OS supports IME, this function will Enable/Disable the user's ability to interface with the IME for
// in the GameOS application. If <enabledDisabled> is false, the user will be unable to bring up the input
// method editor's interface via ALT-~.
//
void _stdcall gos_EnableIME( bool enabledDisabled );

//
// If the user's OS supports IME, and the IME is enabled (see above), the application can forcibly switch the IME to
// the active state. When active, the user's keypresses will be fed to the IME for clarification via the IME interface
// and candidate list. Note that this is the programatic equivalent of the user pressing ALT-~.
//
void _stdcall gos_ToggleIME( bool activeInactive );

//
// If the user's OS supports IME, set text entry caret screen position (Used to enable the localization IME pop-up
// at the correct place):
//
void _stdcall gos_PositionIME( DWORD x, DWORD y );

//
// Finalize current composition string. An application should call this function when focused edit box is clicked
//
void _stdcall gos_FinalizeStringIME();

//
// Sets IME support level (2 or 3)
// 2 - Composition string is drawn by IME UI library. GOS application receives characters when composition string is finalized.
// 3 - Composition string is drawn by GOS application (default). GOS application receives characters and control keys whenever composition string changes.
//
void _stdcall gos_SetIMELevel( DWORD dwImeLevel );

//
// Sets appearance of IME UI
//
void _stdcall gos_SetIMEAppearance( const gosIME_Appearance* pia );

//
// Gets appearance of IME UI
//
void _stdcall gos_GetIMEAppearance( gosIME_Appearance* pia );


//
// Returns a localized string describing a date as either short form "02/03/2000" or Verbose form "Wednesday, May 3rd, 1999"
//
// If the Year, Month and Day are -1 the current time is used
//
char* __stdcall gos_GetFormattedDate( bool Verbose, WORD Year=-1, WORD Month=-1, WORD Day=-1 );




//
// Returns a localized string describing a time "11:45:32 PM"
//
// If the Hours, Minutes and Seconds are -1 the current time is used
//
char* __stdcall gos_GetFormattedTime( WORD Hour=-1, WORD Minute=-1, WORD Second=-1 );





#pragma pack(pop)
