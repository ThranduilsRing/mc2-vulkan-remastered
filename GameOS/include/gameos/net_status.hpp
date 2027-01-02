#pragma once
//===========================================================================//
// File:	 gameos/net_status.hpp
//
// Network API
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

#pragma pack(push,4)

//////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////
// *************************    NETWORK API	  ************************* //
//////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////
//

//
// Should be called before gos_StartNetworkGame - will see if the application was launched by
//  a lobby. This will join the game and be ready to send and recieve packets.
//  If the application was not launched by a lobby false will be returned. When the game gets
//  launched by a lobby server the command line will be "-lobby" - the game should bypass any
//  user interface and call gos_NetCheckLobby() as soon as possible.
//
bool __stdcall gos_NetCheckLobby();

//
// Enters GameOS 'modal scripts' that prompt for join/create network game.
//  Will only return if the user joins or creates a game and packets can be
//  sent, or will return false if the user cancels.
//
// GameOptionsScript is legacy and should be set to 0
// When Secure is true, encrypted packets are allowed and certain DPLAY messages will be encrypted and signed.
//
bool __stdcall gos_NetStartGame( char* GameOptionsScript, bool Secure=0 );


//
// Returns networking information
//
enum gosNetInfo
{
	gos_Networking,				// (DWORD)  Returns TRUE if in a networked game
	gos_AmITheServer,			// (DWORD)  Returns TRUE if you created the game (FALSE=Joined)
	gos_NumberOfPlayers,		// (DWORD)  Returns the number of players in the game
	gos_MyIPAddress,			// (char*)  Returns string of IP address.  Can be 0.0.0.0 in non-tcpip games
	gos_MyID,					// (DWORD)  Returns a PlayerID for this machines player NUMBER
	gos_ServerID,				// (DWORD)  Returns a PlayerID that represents the current server
	gos_AllID,					// (DWORD)  Returns a PlayerID that represents 'All Players'
	gos_PlayerName,				// (char*)  Returns a char* for the player NUMBER passed in the parameter
	gos_PlayerID,				// (DWORD)  Returns a PlayerID for the player NUMBER passed in the parameter
	gos_PlayerNumber,			// (DWORD)  Returns a NUMBER for the PlayerID passed in the parameter (or 0xffffffff if not found)
	gos_LockedStatus,			// (DWORD)  Returns TRUE if the game is currently locked
	gos_GameSecure,				// (DWORD)	Returns TRUE if the host created the game as a secure game
	gos_GamePassword,			// (char*)	Returns NULL or a pointer to the ASCII password used to create or join the game
//
// Networking status information
//
	gos_PacketsSentLastFrame,	// (DWORD)  Returns number of packets sent in the past frame to the player NUMBER passed
	gos_PacketsFromLastFrame,	// (DWORD)  Returns number of packets recieved in the past Frame from the player NUMBER passed
	gos_BytesSentLastFrame,		// (DWORD)  Returns number of bytes sent in the past Frame to the player NUMBER passed
	gos_BytesFromLastFrame,		// (DWORD)  Returns number of bytes recieved in the past Frame from the player NUMBER passed
	gos_BandwithSentLastFrame,	// (DWORD)  Returns total number of bytes sent in the past Frame to the player NUMBER passed (including packet overhead)
	gos_BandwithFromLastFrame,	// (DWORD)  Returns total number of bytes recieved in the past Frame from the player NUMBER passed (including packet overhead)
	gos_PacketsLostLastFrame,	// (DWORD)  Returns number of packets lost from the player NUMBER passed (based on packet numbers and retries)
	gos_LatencyLastFrame,		// (DWORD)  Returns the average response time for any guaranteed packets sent in the last frame to the player NUMBER
	gos_GetMessageSendQueue,	// (DWORD)  Returns the number of messages still in this machines send queue to the player NUMBER passed
	gos_GetNumOutboudWindows,	// (DWORD)  Returns the number of outbound window objects that exist
	gos_GetOutboundWindowSize,	// (DWORD)	Returns the current number of outstanding packets sent to a given outbound message window object
	gos_GetOB_NxtPkt2Send,		// (DWORD) Returns the next packet number to send for a specified outbound window index
	gos_GetOB_LstPktRcvd,		// (DWORD) Returns the last packet received from a specified outbound window index
	gos_GetOB_LstPktTheyRcvd,	// (DWORD) Returns the last packet that the specified outbound window index received
//
// Internal functions used for browsing, creating and joining games
//
	gos_InformationAboutGame,	// (BYTE*)  Returns a pointer to 16 bytes of information from the game, Name=Game Name  (Games set this in Environment.NetGameInfo)
	gos_NumberOfGames,			// (DWORD)  Returns the number of Games found on network
	gos_NameOfGame,				// (char*)  Returns the name of the Game with the parameter passed
	gos_IsGamePassworded,		// (DWORD)	Returns true if the game name passed is passworded, Name=Game Name
	gos_IsGameSecure,			// (DWORD)	Returns true if the game name passed is secure, Name=Game Name
	gos_IsGameLocked,			// (DWORD)	Returns true if the game name passed is locked so no more players can enter, Name=Game Name
	gos_NumberOfPlayersInGame,	// (DWORD)  Returns number of players in a game, Name=Game Name
	gos_MaxPlayersInGame,		// (DWORD)  Returns maximum number of players in a game, Name=Game Name
	gos_NameOfPlayersInGame,	// (char*)  Return players name - Parameter=Player #, Name=Game Name.
	gos_NumberOfModems,			// (DWORD)  Returns the number of modems installed
	gos_NameOfModem,			// (char*)  Returns the name of the modem number passed
	gos_NumberOfSerialPorts,	// (DWORD)  Returns the number of serial ports installed
	gos_NameOfSerialPort,		// (char*)  Returns the name of the serial port number passed


};




//
// Flags that can be used in NetPacket.Flags
//
enum gosNetFlags
{
	gosNetFlag_guaranteed=1,	// Will arrive at destination in order and guaranteed.
	gosNetFlag_encrypt=2,		// Will encrypt the packet before sending (only valid in a secure game)

};

//
// These are the system messages that may be recieved by the application
//
const BYTE gosNet_PlayerAdded=240;		// FromID will contain the new PlayerID of the player. gos_NetInformation(gos_NumberOfPlayers) will be greater than last game logic.
const BYTE gosNet_PlayerDeleted=241;	// FromID will contain the old PlayerID of the player. gos_NetInformation will work with this ID only for the remainder of the current GameLogic. (Packets sent to the player will be ignored)
const BYTE gosNet_GameEnded=242;		// The server has ended the network game. This is the last packet the game will see.
const BYTE gosNet_Ping=243;				// Used to send a ping packet. You will eventually receive back a ping packet containing four DWORD containing the milliseconds time at each end of a 'double ping'.
const BYTE gosNet_Heartbeat=244;		// Used to send a heartbeat packet to keep the outbound window up to date.

//
//
// This is a network packet header for sent and recieved packets. This is not sent with each packet, it just contains packet information
//
//
#pragma pack(push,1)

struct _NetPacket
{
	DWORD	FromID;					// Filled in by when packets are recieved
	DWORD	ToID;					// Must be filled in to send a packet

	WORD	Flags;					// Information flags (see gosNetFlag_*) - only valid on sending messages

	double	TimeStamp;				// Timestamp set by GameOS when the packet was recieved

	WORD	Length;					// Number of bytes of data.

	BYTE	Type;					// Type of message (224-> System messages)

	void	*pData;					// Pointer to message data

}; using NetPacket = _NetPacket;

#pragma pack(pop)









//
// If this computer is the server these commands can be used
//
enum gos_NetCommands
{
	gos_Command_KillPlayer,			// Remove the player with PlayerID == Data1 from the game
	gos_Command_LockGame,			// Datat1=1 to lock the game, 0=to unlock the game - no more players can join when a game is locked
	gos_Command_UpdateGameData,		// Updates the 'game data' from Environment.NetGameInfo - so players enumerating games can see the changes
	gos_Commend_UpdateMaxPlayers,	// Updates the number of maximum players allowed in a game from Environment.NetworkMaxPlayers

};



















#pragma pack(pop)
