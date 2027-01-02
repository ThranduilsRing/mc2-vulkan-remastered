#pragma once
//===========================================================================//
// File:	 gameos/machine.hpp
//
// Machine information API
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
#include "statistics.hpp"

#pragma pack(push,4)

//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// *************************   Machine Information API  *********************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

enum gosSetting
{
	gos_Set_MouseCursor,					// 0=Disable cursor (default), 1=Enable cursor (Hardware if possible)
	gos_Set_SkipRender,						// When this is set to 1 there will be no rendering for the current frame. Can be used to skip frames when behind.
	gos_Set_NextGameLogicTime,				// Value is the number of Milliseconds between the last GameLogic and the next. GameOS will 'spin' until this time is met.
	gos_Set_TriggerBrowser,					// Value is a (char*) pointing to an address ie: "http:\\microsoft.com"
	gos_Set_LoseFocusBehavior,				// 0=Slow to 10Hz (default), 1=Pause game, 2=Run at full speed, 3=run at full speed, max 60 Hz
	gos_Set_IgnoreMaxUV,					// 1=Disable the maximum U,V message assert. This is for apps in development that have u,v's larger than the card can handle
	gos_Set_IgnoreVSYNC,					// When 1 and in full sreen mode, GameOS will use BLT not FLIP. This means the game is not limited by the refresh rate.
	gos_Set_CaptureScreen,					// 1=Grab BMP screen shot, 0=Grab JPG screen shot
	gos_Set_MinMaxApp,						// Force application to minimize (Value==0) or maximize (Value!=0)
	gos_Set_NumLockMode,					// 0=force off, 1=force on, 2= don't care (default)
	gos_Set_CapsLockMode,					// 0=force off, 1=force on, 2= don't care (default)
	gos_Set_ScrollLockMode					// 0=force off, 1=force on, 2= don't care (default)
};

//
//
//
DWORD __stdcall gos_EnableSetting( gosSetting Setting, DWORD Value );





enum MachineInfo
{
	gos_Info_HasAGPAvailable,				// (DWORD)  FALSE when no AGP memory available (assume a low end card)
	gos_Info_HasGuardBandClipping,			// (DWORD)  TRUE when card be passed vertices from at least -2047,-2047 to 2047,2047 without errors
	gos_Info_TextureOffset,					// (DWORD)  TRUE when a -0.625 texel offset is being applied to u,v coords to make text readable - Only the Riva128 requires this. (Normally 0.4375 is subtracted from the PIXEL x,y coords)
	gos_Info_TextureSize,					// (DWORD)  Returns currently selected texture width/height in pixels (or 1 for no texture)

	gos_Info_GetProcessorInfo,				// (char*)  Returns a user readable string that shows the processor (ie: Intel Pentium III)
	gos_Info_GetNumberProcessors,			// (DWORD)	Returns the number of processors in the system
	gos_Info_GetProcessorSpeed,				// (DWORD)	Returns the processor speed in MHz, ie: 400  (This is approximate, never check for ==400 or >200 - or anything similar. use >180 for 200Mhz or above for example)

	gos_Info_GetOSInfo,						// (char*)	Returns a user readable string that shows the operating system (ie: Windows 98 GOLD)
	gos_Info_GetMemorySize,					// (DWORD)  Returns the amount of memory the machine has in bytes
	gos_Info_GetVirtualMemorySize,			// (DWORD)  Returns the amount of virutal memory the machine has in bytes
	gos_Info_NumberDevices,					// (DWORD)  Number of devices GameOS can render to (always at least 1)
	gos_Info_GetDeviceName,					// (char*)  Returns the name of the device specified in Param1 (Riva TNT, Voodoo 1 etc...)
	gos_Info_GetDeviceVendorID,				// (DWORD)  Returns the vendor of the device specified in Param1 (0x121a=3Dfx for example - See Videocard.cpp for complete list)
	gos_Info_GetDeviceDeviceID,				// (DWORD)  Returns the DeviceID of the device specified in Param1 (2=Voodoo2 for example - See Videocard.cpp for complete list)
	gos_Info_GetDeviceVideoMemory,			// (DWORD)	Returns the amount of video memory available (for front/back/z buffers etc..) for device specified in Param1
	gos_Info_GetDeviceLocalMemory,			// (DWORD)	Returns the amount of local video memory available (may be the same as above) for device specified in Param1
	gos_Info_GetDeviceAGPMemory,			// (DWORD)	Returns the amount of AGP video memory available (may be 0 on non-agp cards) for device specified in Param1
	gos_Info_GetDeviceDriverVersionHi,		// (DWORD)  Returns the Hi DWORD version number of the Device specified in param 0
	gos_Info_GetDeviceDriverVersionLo,		// (DWORD)  Returns the Lo DWORD version number of the Device specified in param 0
	gos_Info_NumberValidModes,				// (DWORD)	Returns the number of valid modes for device Param1, bitdepth Param2 (16 or 32 only)
	gos_Info_GetValidMode,					// (DWORD)	Returns a DWORD containing HIWORD=Width, LOWORD=Height of device 'Param1' for bitdepth 'Param2', mode number Param3
	gos_Info_ValidMode,						// (DWORD)  Param1=Device, Param2=Width, Param3=Height. Returns true if card supports mode (ie: 1024*768)
	gos_Info_CanDeviceHardwareGamma,		// (DWORD)	Returns true if the gamma of the display will be adjusted using HARDWARE or SOFTWARE (software is much slower)
	gos_Info_CanDeviceAntiAlias,			// (DWORD)  Returns true if the device specified in Param1 can render antialiased
	gos_Info_CanDeviceRender32Bit,			// (DWORD)  Returns true if the device specified in Param1 can render in 32 bit mode
	gos_Info_CanDeviceRenderStencil,		// (DWORD)  Returns 1 if the device specified in Param1 can render with a stencil buffer, 2 if the device requires 32 bit mode before stencils work

	gos_Info_CanMultitextureLightMap,		// (DWORD)  TRUE when single pass light mapping is available
	gos_Info_CanMultitextureSpecularMap,	// (DWORD)  TRUE when single pass specular mapping is available
	gos_Info_CanMultitextureDetail,			// (DWORD)  TRUE when single pass detail texturing is available

	gos_Info_CanAlphaOneOne,				// (DWORD)	TRUE when the card can support Alpha ONE:ONE blending
	gos_Info_CanAlphaTest,					// (DWORD)	TRUE when the card can support Alpha testing (GameOS will enable AlphaInvAlpha blending)
	gos_Info_CanClampTextures,				// (DWORD)	TRUE when texture address mode CLAMP is available (GameOS will default to wrap)
	gos_Info_CanModulateAlpha,				// (DWORD)	TRUE when ModulateAlpha is a supported mode (GameOS will default to Modulate)
	gos_Info_CanSpecular,					// (DWORD)	TRUE when specular is supported (GameOS will ignore all specular otherwise)

	gos_Info_GetDoubleClickTime,			// (DWORD)  Number of milliseconds between mouse clicks

	gos_Info_GetMaximumUVSize,				// (DWORD)  Returns the maximum U,V size for the texture size passed as Param1 (if 0 is returned, there is no maximum)
	gos_Info_IsMouseInSideWindow,			// (DWORD)  Returns 0 when the windows mouse is OVER the game window, or in full screen mode. Otherwise returns the absolute number of pixels away from the window the mouse is.

	gos_Info_GetPixelColor,					// (DWORD)	Returns a 32 bit ARGB value for the pixel at screen location Param1=x, Param2=y. Param3=0 for back buffer, 1 for CopyBuffer (Dirty Rectangle mode). This API only valid during GameLogic or before SetupViewPort.

	gos_Info_CanHardwareTandL,				// (DWORD)	TRUE when current mode is using hardware T&L
	gos_Info_GetMaximumActiveLights,		// (DWORD)	Maximum number of active lights allowed in current mode (Can be -1 for infinite)
	gos_Info_GetVertexBlendMatrices,		// (DWORD)  Returns 0 or 1 currently. The is the maximum number of vertex blend weights the hardware can blend.

	gos_Info_GetApplicationStatus,			// (DWORD)  Bit 0 is true when the app is active, Bit 1 is true when the app has keyboard focus, Bit 2 is true when no rendering can occur (ie: Control Alt Delete Pressed)
	gos_Info_GetDesktopResolution,			// (DWORD)	Get the resolution of the desktop (high word is vertical, low word is horizontal)
	gos_Info_GetDesktopBitDepth,			// (DWORD)	Get the bitdepth of the desktop

	gos_Info_GetIMEStatus,					// (DWORD)  Bit 0 is true when the IME is open.
	gos_Info_GetKeyboardLayout,				// (DWORD)	Returns the current users keyboard layout from windows

	gos_Info_GetMaximumTextureWidth,		// (DWORD)  Maximum width in texels of a texture or mipmap level.
	gos_Info_GetMaximumTextureHeight,		// (DWORD)  Maximum height in texels of a texture or mipmap level.

	gos_Info_CanBumpEnvMap,					// (DWORD)	TRUE when current mode supports bump environment maps
	gos_Info_CanBumpDotMap,					// (DWORD)  Returns 1 if the current mode supports normal maps (dotproduct3)

	gos_Info_HardwareGammaControl,			// (DWORD)	TRUE if full screen and hardware gamma control possible. Otherwise slower software gamma emulation is used
	gos_Info_HardwareBrightnessControl,		// (DWORD)	TRUE if full screen and hardware brightness control possible. Otherwise invalid
	gos_Info_HardwareContrastControl,		// (DWORD)	TRUE if full screen and hardware brightness control possible. Otherwise invalid

	gos_Info_UsingHardwareRenderer,			// (DWORD)	TRUE when using a hardware renderer, 0=Blade. (Environment.renderer may have not been able to support hardware)

	gos_Info_GetIMECaretStatus,				// (DWORD)  TRUE if an edit box should show its caret. When it's FALSE, an edit box shouldn't display caret.
};

//
// Returns machine information, valid for THE CURRENT FRAME ONLY
//
size_t __stdcall gos_GetMachineInformation(MachineInfo info, int Param1 = 0, int Param2 = 0, int Param3 = 0, int Param4 = 0);

int gos_GetWindowDisplayIndex(void);
int gos_GetNumDisplayModes(int displayIndex);
bool gos_GetDisplayModeByIndex(int displayIndex, int modeIndex, int* width, int* height, int* bitDepth);
// Desktop mode size of a display, for hiding resolutions it cannot show. False when unknown or when the run is a harness/offscreen
// run (the display there is not the one being tested), so nothing is clamped.
bool gos_GetDesktopDisplaySize(int DisplayIndex, int* Width, int* Height);

//
//
//
// Internal functions and types - Used by GameOS, not to be called or used by applications
//
//
inline constexpr int gos_ErrorNoContinue = 1;	// No CONTINUE is allowed from errors
inline constexpr auto gos_ErrorNoRegisters = 2;	// Register are not valid (takes address from where called)
inline constexpr int gos_ErrorAssert = 4;	// Set to signify assert ( assumes gos_ErrorNoRegisters )
inline constexpr auto gos_ErrorVerify = 8;	// Set to signify verify ( assumes gos_ErrorNoRegisters )
inline constexpr int gos_ErrorException = 16;	// Set to signify exception handler
inline constexpr int gos_ErrorDump = 32;	// ErrorTitle must be valid
inline constexpr int gos_ErrorPop = 64;	// Pop one more level of stack
inline constexpr int gos_ErrorPop2 = 128;	// Pop two more levels of stack
inline constexpr int gos_ErrorStop = 256;	// Stop - display message
inline constexpr auto gos_ErrorMessage = 512;	// Display message without a STOP: or Verify:
inline constexpr int gos_ErrorFileLine = 1024;// Global variables gosErrorFile and gosErrorLine contain line to display (Pass a COMPLETE path\file name)
inline constexpr int gos_ErrorRetry = 2048;// Retry instead of continue button
inline constexpr int gos_ErrorGameInfoFirst = 4096;// Show the information from GetGameInformation routine immediately after File/Line information
inline constexpr int gos_ErrorAppendRoutine = 8192;// append ' in Routine()+xxx' to the error  (or address if no symbols)
inline constexpr int Stat_Format = 0x40000000;// Used for formatting in statistics
inline constexpr int gos_SpewNoAddCR = 1;	// Don't add "\n" to spew output
extern char* gosErrorFile;
extern DWORD gosErrorLine;
extern void __cdecl InternalFunctionSpew( mc2::czstring Group, mc2::czstring Message, ... );
extern void __cdecl InternalFunctionSpewV( int Flags, mc2::czstring Group, mc2::czstring Message, char* arglist );
extern int __cdecl InternalFunctionStop( mc2::czstring Message, ... );
extern int __cdecl InternalFunctionStop( mc2::czstring Message, mc2::czstring value);
extern int __cdecl InternalFunctionPause( mc2::czstring Message, ... );
extern void __stdcall gosLabRatStart( DWORD Handle );
extern void __stdcall gosLabRatEnd( DWORD Handle );
extern void __stdcall gosLabRatSet( DWORD Handle, DWORD Value );
extern void __stdcall gosLabRatSet( DWORD Handle, float Value );
extern "C" int __stdcall ErrorHandler( int Flags, mc2::czstring Text );
extern gosEnvironment Environment;
struct gos_CycleData
{
	DWORD	Count;
	bool	InsideStartEnd;
	DWORD	Cycles;
	DWORD	StartProcessorCycles;
	__int64	TotalCounter[2];
	__int64	StartCounter[2];
};
#define SPEWALWAYS(x)	InternalFunctionSpew x
#pragma pack(pop)
