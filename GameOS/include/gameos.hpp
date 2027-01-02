#pragma once
//===========================================================================//
// File:	 GameOS.hpp														 //
//																			 //
// This is the main header file for GameOS									 //
//																			 //
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "gameos/prelude.hpp"
#include "gameos/debug.hpp"
#include "gameos/types.hpp"
#include "gameos/video.hpp"
#include "gameos/sound.hpp"
#include "gameos/localization.hpp"
#include "gameos/font.hpp"
#include "gameos/memory.hpp"
#include "gameos/input.hpp"
#include "gameos/time.hpp"
#include "gameos/registry.hpp"
#include "gameos/net_status.hpp"
#include "gameos/utility.hpp"
#include "gameos/render.hpp"
#include "gameos/textures.hpp"
#include "gameos/statistics.hpp"
#include "gameos/machine.hpp"



// LOGGING FOR GosView.exe

#ifdef __cplusplus

///////////////////////////////////////////////////////////////////////////////
/////////////////////////////// GosView Logging ///////////////////////////////
///////////////////////////////////////////////////////////////////////////////
//
//	To log entry/exit of a function or code block, place the LOG_BLOCK macro
//	at or near the start of the code block. GosView.exe splits names wherever
//	'::' or '\' are encountered and constructs a tree control based on these
//	so careful naming choices can assist during analysis.
//
//	e.g:
//
//	void AI::MechMove()
//	{
//		LOG_BLOCK( "MW4\\AI::MechMove" )
//		x += move.x;
//		y += move.y;
//		z += move.z;
//	}
//
///////////////////////////////////////////////////////////////////////////////
///////////////////////////// EVENT LOGGING MACROS ////////////////////////////
///////////////////////////////////////////////////////////////////////////////

#ifdef LAB_ONLY		// debug, armor, or profile

#define LOG_REF(refobj,reftype,refname) static GosLogRef refobj(GosLogRef::reftype,refname,__FILE__,__LINE__)
#define LOG_BLOCK(funcname)											\
LOG_REF(gosLogFuncRef,logEnter,funcname);							\
GosLogFuncScope gosLogFuncScope( gosLogFuncRef );

#define LOG_START_CHECK												\
GosEventLog::LogStartPoint();

#else	// retail
#define LOG_BLOCK(funcname)												
#define LOG_START_CHECK {;}
#endif

///////////////////////////////////////////////////////////////////////////////
///////////////////////// CLASSES FOR GOS MACRO USE ONLY //////////////////////
///////////////////////////////////////////////////////////////////////////////


class GosLogRef
{
	unsigned long	m_Count;
	///void			(*m_pFunc)(GosLogRef &);
	///void			*m_pObj;
	DWORD			m_id;
public:

	enum EventType
	{
		logEnter = 0,	// return must be 1 more than enter
		logReturn = 1,
		logCount,
		logLevel,
		logAlloc,
		logFree,
		logNew,
		logDelete,
		log,
	};
	GosLogRef( EventType type, char *name, char *filename, int lineno );
	operator DWORD() { return m_id; }
	bool ShouldLog() {  m_Count++; return true; }	// change to return (m_pFunc != NULL);
};


class GosEventLog
{
	static std::uint64_t*	pLogBase;
	static DWORD		LogOffset;		// Offset into log in DWORDS
	static DWORD		LogMod;			// Mod in DWORDS
	static DWORD		NullLog[16];
	static bool			WaitingToStart;
	static bool			LoggingInProgress;

	// after stopping, the following members point to the frozen log
	static char *		m_pLogStart1;
	static DWORD		m_nLogSize1;	// size of first part in bytes
	static char *		m_pLogStart2;
	static DWORD		m_nLogSize2;	// size of second part in bytes

public:
	static void Log( DWORD id )
	{
		LogOffset &= LogMod;
		pLogBase[LogOffset++] = id;
		const uint64_t stamp = rdtsc();
		pLogBase[LogOffset++] = stamp;
	}
	static void LogStart();
	static void LogStartPoint();
	static void LogStop();
	static void PushStop();
	static void PopStop();
	static char *LogAddr( int part ) { return part?m_pLogStart2:m_pLogStart1; }
	static DWORD LogBytes( int part ) { return part?m_nLogSize2:m_nLogSize1; }
	static bool Logging() { return LoggingInProgress; }
	static void Cleanup();
};

class GosLogFuncScope
{
private:
	DWORD		 m_Caller;
	static DWORD Current;
public:
	GosLogFuncScope( DWORD newId )
	{
		m_Caller = Current;
		GosEventLog::Log(newId);
		Current = newId+0x00100000;	// so future logs will be the *return* to this function scope
	}
	~GosLogFuncScope()
	{
		if( m_Caller )
		{
			Current = m_Caller;
			GosEventLog::Log(Current);	// i.e. log the return to the function
		}
	}
};

#endif // __cplusplus
