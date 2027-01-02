#pragma once
//===========================================================================//
// File:	 gameos/types.hpp
//
// Application settings and the basic GameOS types
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"
#include "debug.hpp"

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// **********************  Environment Settings  ****************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
struct gosEnvironment
{
//
// Application title and version number
//
	const char*	applicationName;		// "TestApp" or "Pong"
	const char*	version;				// Default is "00.00.00.0000"
	const char*	registryVersion;		// If present, will be used to create a sub folder in the registry (ie: v1.1, v1.2)
	const char*	directoryPath;			// If program path end in this directory, move up levels (ie: "\\Code\\AssassinEditor" or "\\Tools\\PixelWhIP"). "!" will force GameOS NOT to change directory at all (Including DEBUG/RELEASE/PROFILE....)
	const char*	defaultPlayerName;		// used in lobby launch
	bool	allowMultipleApps;		// Allows the game to be run more than once on a single system (network testing)
	DWORD	MegMemoryRequired;		// Megabytes of virtual memory required to run game (default is 64Meg)
	bool	dontClearRegistry;		// When true, the registry is not cleared when the .exe is changed
    // Port addition.
    bool checkCDForFiles;  // check the CD for files when File::open is called
//
// Current screen mode (application can check, but may change from frame to frame)
//
	int		screenWidth;			// 640
	int		screenHeight;			// 480
	int		drawableWidth;			// drawable pixels, e.g. 640
	int		drawableHeight;			// drawable pixels, e.g. 480
	int		bitDepth;				// 16 or 32
	int		FullScreenDevice;		// 0=Primary, 1=2nd video card (ie: 3Dfx) etc...
	int		Renderer;				// 0=Try hardware, fallback to software, 1=RGB, 2=Refrast, 3=Blade
	bool	fullScreen;				// Application start running full screen or in a window?
	bool	disableZBuffer;			// When true no Z buffer surface will be created
	bool	AntiAlias;				// When true full screen antialiasing will be enabled if possible
	bool	RenderToVram;			// When true Blade applications will render directly to video memory (speed-up if no alpha is used)
	bool	Stencil;				// When true an 8 bit stencil buffer will be enabled if possible
	bool	TripleBuffer;			// When true, full screen modes will be triple buffered, else double buffered
	bool	MaxRefreshRate;			// When true, full screen modes will use the maximum card refresh rate, else 60hz.
	int		DirtyRectangle;			// Bit 0=Enabled, Bit 1=Save Z buffer rectangles too, Bit 2=Save directly in system memory (don't try video memory).
	int		DisableLowEndCard;		// When set to 1 and video cards in VideoCard.cpp with the LowEndCard flag set will have hardware acceleration disabled
	DWORD	MinimumTextureMemory;	// If this value is !=0 it specifies the minimum TEXTURE memory required otherwise hardware acceleration is disabled
//
// Keys used by GameOS (Use 0 to disable them, or see keycodes later in this header)
//
	DWORD	Key_FullScreen;			// Default is KEY_F4	(Enter/exit full screen mode)
	DWORD	Key_SwitchMonitors;		// Default is KEY_F5	(Change video cards - nvidia/voodoo etc...)
	DWORD	Key_Exit;				// Default is KEY_ESC	(Exit full screen mode or exit game)
//
// Debugging settings
//
	const char*	debugLog;				// File to dump info to, or "debugger" to the debug console
	const char*	spew;					// List of groups to dump to debuglog - eg: GameOS_Texture, GameOS_DirectDraw
	bool	TimeStampSpew;			// adds the current time stamp to all spews
	DWORD	MemoryManager;			// 0=custom memory manager, 1=windows memory manager, 2=
	DWORD	memoryTraceLevel;		// How many levels of stack to walk when tracing memory allocations
//
// Game related functions
//
	float	MaxTimeDelta;			// Maximum time delta in seconds allowed between calls to gos_GetElapsedTime(); (Typical value = 1.0f)
	float	MinimumTimeDelta;		// If the time delta is greater than MaxTimeDelta, return this time to the application. (Typical value = 1.0f/30.0f)
//
// Sound-related application information
//
	bool	soundDisable;			// false = disable all sound, true = enable all sound
	bool	soundHiFi;				// true = 44Khz sound, false = 22KHz
	int		soundDevice;			// 0 = primary/default, # = device enum
	int		soundChannels;			// Default number of sound channels, for example 8
	int		soundForceCache;		// 0 = never force a stream resource into cached resource else # bytes under which to force resource to cached if streamed
	bool	soundMixInHardware;		// 0=no mixing sound in hardware (default), 1=mix sound in hardware, if available.
//
// Network settings
//
	bool	NetworkGame;			// Is this game going to be network aware?
	bool	DirectPlayProtocol;		// If this instance is the server, should we use the DirectPlay protocol?
	union {
	BYTE	NetworkGUID[16];		// This is the DirectPlay GUID that must be unique for the game
	GUID	GameGUID;				// Note that this union allows access as GUID but byte order will changing depending on initialization
	};								// All initialization of this code should use GameGUID from now on
	DWORD	NetworkMaxPlayers;		// The maximum number of players allowed in this game.
	BYTE	NetGameInfo[16];		// Information about the current network game (this can be enumerated from other network games before you join them)
	char* (__stdcall *DecodeGameInfo)(void*Data);	// GameOS will call this routine if present to decode the 16 bytes of network game information.
	char*	ZoneMatchServerIP;      // Typical value is ZoneMatch.zone.com
    int     ZoneAdvertisePort;      // Port games will be advertised on.  This is the port ZoneMatch connects to to receive updates to a game's state.  Don't
                                    // confuse this with the game's port, which would be the port that actual clients who want to play the game would connect
                                    // to.  Typical value is APP_QUERY_PORT (27999)

	bool	NetServerMigration;		// When true, the server player can quit and the game will continue (another machine will become the server)
//
// Controller settings
//
	bool ButtonsAsKeys;				// when true, gos_GetKey will return events for controller button presses
	bool allowDoubleClicks;			// make double-click messages available to the application (default is false)
//
// Raid Database settings
//
	const char* RaidFilePath;				//	The path where the exception files for your project should be stored. They will be referred to by hyperlink in the bug description.
	const char* RaidCustomFields;			//  A string containing key-value pairs of Raid Database column name and the value for that record. the column must be of type var-char with a width of 32 (standard raid list)
	const char* RaidDataSource;			//  The raid data source name (can be retrieved from your odbc control panel or the registry once an rdq has been opened on your machine.
	const char* RaidDescTemplate;			//	A string sets the default text that appears in the description of the bug eg. Description: \n REPRO STEPS: \n etc.
//
//
//
//
// These are legacy and will be deleted
//
	DWORD	NetworkMinPlayers;		// The minimum number of player required to start a game
	DWORD	AllowJoinInProgress;	// When true 'join in progress' is enabled for this network game
	DWORD	Texture_S_256;			// Number of 256*256 Solid texture heap pages
	DWORD	Texture_S_128;			// Number of 128*128 Solid texture heap pages
	DWORD	Texture_S_64;			// Number of   64*64 Solid texture heap pages
	DWORD	Texture_S_32;			// Number of   32*32 Solid texture heap pages
	DWORD	Texture_S_16;			// Number of   16*16 Solid texture heap pages
	DWORD	Texture_K_256;			// Number of 256*256 Keyed texture heap pages
	DWORD	Texture_K_128;			// Number of 128*128 Keyed texture heap pages
	DWORD	Texture_K_64;			// Number of   64*64 Keyed texture heap pages
	DWORD	Texture_K_32;			// Number of   32*32 Keyed texture heap pages
	DWORD	Texture_K_16;			// Number of   16*16 Keyed texture heap pages
	DWORD	Texture_A_256;			// Number of 256*256 Alpha texture heap pages
	DWORD	Texture_A_128;			// Number of 128*128 Alpha texture heap pages
	DWORD	Texture_A_64;			// Number of   64*64 Alpha texture heap pages
	DWORD	Texture_A_32;			// Number of   32*32 Alpha texture heap pages
	DWORD	Texture_A_16;			// Number of   16*16 Alpha texture heap pages

//
// This flag suppresses the "No 3D Acceleration" message when not full screen.
// MC2 needs this so that the initial MessageBox can display a warning about sniffing you machine.
// At any time during the release builds, the game will be full screen.
	bool	Suppress3DFullScreenWarning;

// Now functions GameOS can call in the application

// Returns custom data used in special places by GameOS
	void * (__cdecl *GetSpecialGameData)(int data_type, ...);
//
// Returns a string containing game data
//  This is called during error routines, so NO errors must be able to occur in this routine.
//  Do not assume DirectX or your memory heap etc.. are valid.
//
	char* (__stdcall *GetGameInformation)();		
//
// Called ONCE only, after GameOS has been setup, just before main loop starts
//  All memory should be allocated and all structures should be cleared
//
	void (__stdcall *InitializeGameEngine)();
//
// Called each main loop, game should move 'one tick' if DoTimedGameLogic is not set
//  Do not update the display, just do the game logic.
//
	void (__stdcall *DoGameLogic)();
//
// Called each main loop, game should update it's sound and video renderers.
//  This is the only time draw or sound functions within the game are valid.
//  These are not allowed during DoGameLogic so renders may be skipped during
//  heavy loads or during 'fast playback' of a logfile.
//
	void (__stdcall *UpdateRenderers)();
//
// GameOS will call this once it comes out of the main loop, before it shuts down
//  No display updating should be attempted. This should be used to free all memory.
//
	void (__stdcall *TerminateGameEngine)();
//
//
//
//
// Applications can use thie to 'hook into' the gos_GetFile function.
//
// This allows you to 'catch' all the gos_GetFile calls. If you wish to have a compressed file system,
// or manage your own content directories, this API will allow you to catch all the access to the disk
// that GameOS does. All texture reading and gosScript file access goes through this API. If this hook
// function is 0 (default) then the calls will go to gos_GetFile. If you put the address of your own
// function there, GameOS will jump to that function. GameOS will check for gos_GetFIle being called
// again during this function and allow it to read from the disk normally.
//
	void (__stdcall *HookGetFile)( mc2::czstring FileName, BYTE** MemoryImage, DWORD* Size );

// Other file API calls available to hook

	bool (__stdcall *HookDoesFileExist)( mc2::czstring FileName);

};



//
// GameOS will call this function once, before it sets anything up.
//  NO errors must occur, or any GameOS functions called.
//  Only the environment structure should be setup.
//  The structure is cleared by GameOS, so any unused data or functions can be left empty.
//
// The command line that was used to start the game is passed
//
void __stdcall GetGameOSEnvironment( mc2::czstring CommandLine );
//
// Called by the Game to cause GameOS to quit and exit (at the end of the current frame - not immediatly)
//
void __stdcall gos_TerminateApplication();













#pragma pack(pop)
