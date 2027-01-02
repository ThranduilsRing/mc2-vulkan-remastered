#pragma once
//===========================================================================//
// File:	 gameos/input.hpp
//
// Keyboard, joystick and mouse API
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

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// **************************	 KEYBOARD API	 ****************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////////
// A list of the "buttons" on a keyboard.
enum gosEnum_KeyIndex
{
	KEY_ESCAPE		= 0x1B,
	KEY_1			= '1',
	KEY_2			= '2',
	KEY_3			= '3',
	KEY_4			= '4',
	KEY_5			= '5',
	KEY_6			= '6',
	KEY_7			= '7',
	KEY_8			= '8',
	KEY_9			= '9',
	KEY_0			= '0',
	KEY_MINUS		= 0xBD,		// - on main keyboard
	KEY_EQUALS		= 0xBB,
	KEY_BACK		= 0x08,		// Backspace
	KEY_TAB			= 0x09,
	KEY_Q			= 'Q',
	KEY_W			= 'W',
	KEY_E			= 'E',
	KEY_R			= 'R',
	KEY_T			= 'T',
	KEY_Y			= 'Y',
	KEY_U			= 'U',
	KEY_I			= 'I',
	KEY_O			= 'O',
	KEY_P			= 'P',
	KEY_LBRACKET	= 0xDB,
	KEY_RBRACKET	= 0xDD,
	KEY_RETURN		= 0x0D,		// Enter on main keyboard
	KEY_LCONTROL	= 0x11,		// Both controls (not left)
	KEY_A			= 'A',
	KEY_S			= 'S',
	KEY_D			= 'D',
	KEY_F			= 'F',
	KEY_G			= 'G',
	KEY_H			= 'H',
	KEY_J			= 'J',
	KEY_K			= 'K',
	KEY_L			= 'L',
	KEY_SEMICOLON	= 0xBA,
	KEY_APOSTROPHE	= 0xDE,
	KEY_GRAVE		= 0xC0,		// accent grave
	KEY_LSHIFT		= 0x10,		// Both shifts (not left)
	KEY_BACKSLASH	= 0xDC,
	KEY_Z			= 'Z',
	KEY_X			= 'X',
	KEY_C			= 'C',
	KEY_V			= 'V',
	KEY_B			= 'B',
	KEY_N			= 'N',
	KEY_M			= 'M',
	KEY_COMMA		= 0xBC,
	KEY_PERIOD		= 0xBE,		// . on main keyboard
	KEY_SLASH		= 0xBF,		// / on main keyboard
	KEY_RSHIFT		= 0x10,		// Both shifts, not just right
	KEY_MULTIPLY	= 0x6A,		// * on numeric keypad
	KEY_LMENU		= 0x12,		// Both Alt keys
	KEY_SPACE		= 0x20,
	KEY_CAPITAL		= 0x14,
	KEY_F1			= 0x70,
	KEY_F2			= 0x71,
	KEY_F3			= 0x72,
	KEY_F4			= 0x73,
	KEY_F5			= 0x74,
	KEY_F6			= 0x75,
	KEY_F7			= 0x76,
	KEY_F8			= 0x77,
	KEY_F9			= 0x78,
	KEY_F10			= 0x79,
	KEY_NUMPAD7		= 0x67,
	KEY_NUMPAD8		= 0x68,
	KEY_NUMPAD9		= 0x69,
	KEY_SUBTRACT	= 0x6d,		// - on numeric keypad
	KEY_NUMPAD4		= 0x64,
	KEY_NUMPAD5		= 0x65,
	KEY_NUMPAD6		= 0x66,
	KEY_ADD			= 0x6b,		// + on numeric keypad
	KEY_NUMPAD1		= 0x61,
	KEY_NUMPAD2		= 0x62,
	KEY_NUMPAD3		= 0x63,
	KEY_NUMPAD0		= 0x60,
	KEY_DECIMAL		= 0x6e,		// . on numeric keypad
	KEY_F11			= 0x7a,
	KEY_F12			= 0x7b,
	KEY_F13			= 0x7c,		// (NECPC98)
	KEY_F14			= 0x7d,		// (NECPC98)
	KEY_F15			= 0x7e,		// (NECPC98)
	KEY_KANA		= 0x15,		// (Japanese keyboard)
	KEY_CONVERT		= 0x1c,		// (Japanese keyboard)
	KEY_NOCONVERT	= 0x1d,		// (Japanese keyboard)
	KEY_YEN			= 0xdc,		// (Japanese keyboard)
	KEY_NUMPADEQUALS= 0x92,		// 	= on numeric keypad (NECPC98)
	KEY_CIRCUMFLEX	= 0xde,		// (Japanese keyboard)
	KEY_AT			= 0xc0,		// (NECPC98)
	KEY_COLON		= 0xba,		// (NECPC98)
	KEY_UNDERLINE	= 0xdf,		// (NECPC98)
	KEY_KANJI		= 0x19,		// (Japanese keyboard)
	KEY_STOP		= 0x13,		// (NECPC98)
	KEY_AX			= 0x96,		// (JapanAX)
	KEY_UNLABELED	= 0x97,		// (J3100)
	KEY_NUMPADENTER	= 0x0D,		// Enter on numeric keypad
	KEY_RCONTROL	= 0x11,		// Both controls (not right),
	KEY_NUMPADCOMMA	= 0x6c,		// , on numeric keypad (NECPC98)
	KEY_DIVIDE		= 0x6F,		// / on numeric keypad
	KEY_SYSRQ		= 0x2C,
	KEY_RMENU		= 0x12,		// Both Alt keys
	KEY_HOME		= 0x24,		// Home on arrow keypad
	KEY_CENTER		= 0x0c,		// Key 5 on the numeric keypad
	KEY_UP			= 0x26,		// Up Arrow on arrow keypad
	KEY_PRIOR		= 0x21,		// Pg Up on arrow keypad
	KEY_LEFT		= 0x25,		// Left Arrow on arrow keypad
	KEY_RIGHT		= 0x27,		// Right Arrow on arrow keypad
	KEY_END			= 0x23,		// End on arrow keypad
	KEY_DOWN		= 0x28,		// Down Arrow on arrow keypad
	KEY_NEXT		= 0x22,		// PgDn on arrow keypad
	KEY_INSERT		= 0x2D,		// Insert on arrow keypad
	KEY_DELETE		= 0x2E,		// Delete on arrow keypad
	KEY_LWIN		= 0x5B,		// Left Windows key
	KEY_RWIN		= 0x5C,		// Right Windows key
	KEY_APPS		= 0x5D,		// AppMenu key
	KEY_NUMLOCK		= 0x90,		// NUMLOCK
	KEY_PAUSE		= 0x13,		// PAUSE Key
	KEY_LALT		= 0xE2,		// left Alt
	KEY_RALT		= 0xE6,		// right Alt
	KEY_LMOUSE		= 1,		// Left mouse button
	KEY_MMOUSE		= 2,		// middle mouse button
	KEY_RMOUSE		= 3,		// right mouse button
	KEY_MOUSEX1		= 4,		// New mouse button 1
	KEY_MOUSEX2		= 5,		// New mouse button 2
};

enum gosEnum_KeyStatus
{
	KEY_FREE,
	KEY_PRESSED,
	KEY_HELD,
	KEY_RELEASED,
};

enum gosEnum_KeyDeviceType
{
	KEYDEV_KEYBOARD = 0x00000000,
	KEYDEV_JOYSTICK = 0x01000000,
};

enum { KEYDEV_MASK = 0xff000000 };

//////////////////////////////////////////////////////////////////////////////////
// Get the status of key <index>. TRUE means it is pressed, while FALSE means
// it is unpressed.
//
// Mouse buttons are keys 1 to 5: 1 left, 2 middle, 3 right, 4 and 5 the extra buttons of a five-button mouse.
//
gosEnum_KeyStatus __stdcall gos_GetKeyStatus( gosEnum_KeyIndex index );

//////////////////////////////////////////////////////////////////////////////////
// Get extended keys from keyboard.
//
// NULL until a key is pressed
// Low byte is ASCII key values - or 0 when high byte is an extended keycode that is not ASCII
// High byte is a 'gosEnum_KeyIndex' code such as KEY_LEFT )
//
// For example cursor left is		KEY_LEFT<<8
// For example the enter key is		KEY_ENTER<<8 + 13
// For example the 'a' key is		KEY_A<<8 + 'a'
//
// There is an extra bit that may be added on some keyboards to signify an 'extended key'. This bit
// is require to display the correct key name. Applications should only use this bit for the
// gos_DescribeKey function. This extra bit is bit 16, i.e. 0x10000 - This bit SHOULD be masked off
// unless you are going to use the value for gos_DescribeKey.
//
// If Environment.ButtonsAsKeys is set, then gos_GetKey will also get button presses.  The high byte
// of the dword will indicate the type of device (KEYDEV_KEYBOARD or KEYDEV_JOYSTICK); the second
// byte will indicate the ID of the device (always 0 [or 1 for extended keys] for keyboard), ie
// joystick #1 or #2, etc., and the third byte will indicate the button ID on the device.  The low
// byte will always be zero (since these buttons never map to ASCII).  For example, a return value of
// 0x01020300 is button 3 on joystick #2.
//
DWORD __stdcall gos_GetKey();


//
// Returns the displayable name of a key press returned from gos_GetKey() eg: "A", "Cursor Left" or "Enter"
//
auto __stdcall gos_DescribeKey(DWORD key) -> const char*;

//////////////////////////////////////////////////////////////////////////////////
// Clear the client keyboard buffer
void __stdcall gos_KeyboardFlush();











//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// **************************	 JOYSTICK API	 ****************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//
// The various outputs that can be examined by GameOS.
//
enum GOSJoystickAxis
{
	JOY_XAXIS = 0,
	JOY_YAXIS = 1,
	JOY_ZAXIS = 2,
	JOY_THROTTLE = 2,
	JOY_RXAXIS = 3,
	JOY_RYAXIS = 4,
	JOY_RZAXIS = 5,
	JOY_RUDDER = 5,
	JOY_SLIDER1 = 6,
	JOY_SLIDER2 = 7,
	JOY_HAT1 = 8,
	JOY_POV1 = 8,
	JOY_HAT2 = 9,
	JOY_POV2 = 9,
	JOY_HAT3 = 10,
	JOY_POV3 = 10,
	JOY_HAT4 = 11,
	JOY_POV4 = 11,
	JOY_MAX = 12
};


//
// Information returned about each joystick
//
struct gosJoystick_Info
{
	const char*	lpstrName;				// the brand and model name
	DWORD		bAxisValid:JOY_MAX;		// yes/no bitflags.
	DWORD  		nAxes:4;				// number of availab axes
	DWORD  		nButtons:5;				// number of available buttons
	DWORD  		nSliders:4;				// number of slidesr
	DWORD  		nPOVs:4;				// number of point of view hats
	DWORD  		bIsPolled:1;			// whether or not this stick is polled
	DWORD 		bIsForceFeedback:1;
											// 1 spare bit
};

//
// Used in defining a force feedback forces
//
enum gosForce
{
	gosForce_Constant,
	gosForce_Ramp,
	gosForce_Square,
	gosForce_Sine,
	gosForce_Triangle,
	gosForce_SawtoothUp,
	gosForce_SawtoothDown
};

inline constexpr float gosFOREVER = -1.0f;

struct gosJoystick_ForceEnvelope
{
	float fAttackLevel;
	float fAttackTime;
	float fFadeLevel;
	float fFadeTime;
};

struct _gosJoystick_ForceEffect
{
	gosForce	eType;
	bool		bAffectedAxes[12];
	float		fXOrigin, fYOrigin;
	float		fMagnitude;
	float		fDurationSec;
	float		fScale;
	gosJoystick_ForceEnvelope *	lpEnvelope;

	union
	{
		long	lPhase;
		float	fStart;
	};
	union
	{
	 	float	fOffset;
		float	fEnd;
	};
	float	fPeriodSec;

}; using gosJoystick_ForceEffect = _gosJoystick_ForceEffect;

//
// Return the total number of joysticks detected when the application started.
//  This API may take up to 100ms to comlete, so should be called on a 'Refresh button' in an options screen.
//  When a joystick is unplugged during gameplay, you need to call this API to have GameOS 're-detect' it.
//  This will also detect any new joysticks plugged into the computer since the application started.
//
// If ReDetect is 0, the joysticks are not re-init'ed this can take up to two seconds on some hardware
//
DWORD __stdcall gosJoystick_CountJoysticks( bool ReDetect=1 );

//
// Return joystick <index>'s details in structure <gji>
//
void __stdcall gosJoystick_GetInfo( DWORD index, gosJoystick_Info* gji );

//
// Turn the polling of joystick <index> on or off. howOften variable details the
// frequency of polling. A 'howOften' of .5 will poll twice per second, for
// example.	By default, it polls at 30Hz.
//
void __stdcall gosJoystick_SetPolling( DWORD index, bool yesNo, float howOften=0.03333f );

//
// Return the current value of a particular joystick's particular axis. The
// value is mapped internally to range between -1.0f and 1.0f.
// except for POV which are at -1 when at rest, a %clockwise when engaged
//
float __stdcall gosJoystick_GetAxis( DWORD index, GOSJoystickAxis axis );

//
// Return a value (FALSE unpressed, TRUE pressed) for the button <button> on joystick <index>.
//
bool __stdcall gosJoystick_ButtonStatus( DWORD index, DWORD button );

//
// Play the precreated effect <ff>, iterating it <time> times.
//
void __stdcall gosJoystick_PlayEffect( HGOSFORCEEFFECT ff, DWORD times = 1 );

//
// Stop playing <ff>
//
void __stdcall gosJoystick_StopEffect( HGOSFORCEEFFECT ff );

//
// Create a force feedback effect <ff> on joystick <joy>, given the parameters specified in <fe>
//
void __stdcall gosJoystick_CreateEffect( HGOSFORCEEFFECT* ff, DWORD joystick, gosJoystick_ForceEffect* fe );

//
// Load a feedback effect from an FFE file onto joystick <joy>
//
void __stdcall gosJoystick_LoadEffect(HGOSFORCEEFFECT * ff, DWORD joystick, mc2::czstring file);

//
// Update the force feedback effect <ff>, given the parameters specified in <fe>
//
void __stdcall gosJoystick_UpdateEffect( HGOSFORCEEFFECT ff, gosJoystick_ForceEffect* fe );

//
// Deallocate and stop resources dedicated to representing effect <fe>
//
void __stdcall gosJoystick_DestroyEffect( HGOSFORCEEFFECT* fe );

//
// Determine whether a feedback effect is still playing
//
bool __stdcall gosJoystick_IsEffectPlaying(HGOSFORCEEFFECT fe);














//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// ****************************	MOUSE FUNCTIONS	******************************* //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
//
// The mouse position and buttons are read once a frame.
//
// Position returns values converted into position on window. Range is 0.0 to 1.0  (0 to 639 on a 640 wide screen)
// When running in a window this may not match the sum of the deltas, as the windows mouse cursor can have acceleration
//
//
// Deltas returns values as a percentage of screen size. Range is -1.0 to 1.0
//
// ie: 0.5 means half a screen to the right or down
//
// The wheel position is only available as a delta value, Range is -1.0 to 1.0 (999.0 means no wheel)
//
//
// ButtonsPressed are bitflags, 0=Left Button, 1=Right, 2=Middle, 3=X1, 4=X2 (X1 and X2 are on 5 button mice)
//
// If you want to make sure you do not miss mouse clicks, check for the mouse buttons with
//
// You may pass zero as any parameter you do not wish to query
//
void __stdcall gos_GetMouseInfo( float* pXPosition, float* pYPosition, int* pXDelta, int* pYDelta, int* pWheelDelta, DWORD* pButtonsPressed );

//
// This function allows the application to move the windows mouse cursor.
//  It will take effect at the begining of the next frame. (ie: you can only move the cursor once per frame)
//
void __stdcall gos_SetMousePosition( float XPosition, float YPosition );

// MC2_VK_PICK_PROBE test hook: inject a synthetic raw SDL mouse point (window-
// points space) so the pick probe drives the real production normalize path.
void gos_TestSetRawMouse( float winPtX, float winPtY );
// Test hook (UI command channel `drag`): force the left mouse button status read by gos_GetKeyStatus; -1 = real button.
void gos_TestSetLeftButton( int gosKeyStatus );









#pragma pack(pop)
