#include "Platform/Clock.hpp"
//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
//***************************************************************************
//
//								ABLDBUG.CPP
//
//***************************************************************************

#include "mc2_czstring.h"
#include "abldbug_internal.h"

//extern SymTableNodePtr	CurRoutineIdPtr;

//extern long				MaxLoopIterations;

void CheckMouse(void);

//---------------------------------------------------------------------------

long				MaxBreaks = 50;
long				MaxWatches = 50;
DebuggerPtr			debugger = nullptr;

char Debugger::message[512];

#ifdef USE_IFACE

extern aTextObject* ABLDebuggerIn;
extern ScrollingTextWindow* ABLDebuggerOut;

#endif

//***************************************************************************
// WATCH MANAGER class
//***************************************************************************

void* WatchManager::operator new (size_t mySize) {

	void *result = ABL_alloc(ABLPool::Stack, static_cast<unsigned long>(mySize));
	return(result);
}

//---------------------------------------------------------------------------

void WatchManager::operator delete (void* us) {

	ABL_free(ABLPool::Stack, us);
}

//---------------------------------------------------------------------------

long WatchManager::init (long max) {

	maxWatches = max;
	numWatches = 0;

	watches = static_cast<WatchPtr>(ABL_alloc(ABLPool::Stack, max * sizeof(Watch)));
	if (!watches)
		return(-1);

	return(ABL_NO_ERR);
}

//---------------------------------------------------------------------------

void WatchManager::destroy (void) {

	if (watches) {
		ABL_free(ABLPool::Stack, watches);
		watches = nullptr;
	}

	maxWatches = 0;
	numWatches = 0;
}

//***************************************************************************
// BREAK POINT MANAGER class
//***************************************************************************

void* BreakPointManager::operator new (size_t mySize) {

	void *result = ABL_alloc(ABLPool::Stack, static_cast<unsigned long>(mySize));
	return(result);
}

//---------------------------------------------------------------------------

void BreakPointManager::operator delete (void* us) {

	ABL_free(ABLPool::Stack, us);
}

//---------------------------------------------------------------------------

long BreakPointManager::init (long max) {

	maxBreakPoints = max;
	numBreakPoints = 0;

	breakPoints = static_cast<long*>(ABL_alloc(ABLPool::Stack, max * sizeof(long)));
	if (!breakPoints)
		return(-1);

	return(ABL_NO_ERR);
}

//---------------------------------------------------------------------------

void BreakPointManager::destroy (void) {

	if (breakPoints) {
		ABL_free(ABLPool::Stack, breakPoints);
		breakPoints = nullptr;
	}

	maxBreakPoints = 0;
	numBreakPoints = 0;
}

//---------------------------------------------------------------------------

bool BreakPointManager::isBreakPoint (long lineNumber) {

	if (numBreakPoints > 0) {
		for (long i = 0; i < numBreakPoints; i++)
			if (lineNumber == breakPoints[i])
				return(true);
	}
	return(false);
}

//***************************************************************************
// DEBUGGER class
//***************************************************************************

void* Debugger::operator new (size_t mySize) {

	void *result = ABL_alloc(ABLPool::Stack, static_cast<unsigned long>(mySize));
	return(result);
}

//---------------------------------------------------------------------------

void Debugger::operator delete (void* us) {

	ABL_free(ABLPool::Stack, us);
}

//---------------------------------------------------------------------------

long Debugger::init (void (*callback)(mc2::czstring s), ABLModulePtr _module) {

	printCallback = callback;
	module = _module;
	
	if (module) {
		watchManager = module->getWatchManager();
		breakPointManager = module->getBreakPointManager();
	}

	return(ABL_NO_ERR);
}

//---------------------------------------------------------------------------

void Debugger::destroy (void) {

}

//---------------------------------------------------------------------------

long Debugger::print (mc2::czstring s) {

	if (printCallback)
		(*printCallback)(s);
	return(ABL_NO_ERR);
}

//---------------------------------------------------------------------------

void Debugger::setModule (ABLModulePtr _module) {

	module = _module;
	breakPointManager = module->getBreakPointManager();
	watchManager = module->getWatchManager();
	step = module->getStep();
	trace = traceEntry = traceExit = module->getTrace();
}

//---------------------------------------------------------------------------

void Debugger::debugMode (void) {

	//--------------------------------------------------------------------
	// Some assumptions: this will never be called during a smacker movie.

	//-------------------------------------------------------------------------------
	// When we enter debug mode, we grab control of all message handling from windows
	// until we exit ABL debug mode. This way, the ABL system is preserved for
	// debugging...
	debugModule = module;
	
	message[0] = '\0';
	sprintStatement(message);
	print(message);

#ifdef USE_IFACE
	debugCommand = true;
	while (debugCommand) {
		//----------------------------------------------------------
		// Since MSWindows is locked out, we must Unlock the screen,
		// peek for MSWindows messages, then relock it.
		startTime = mc2::platform::Counter();
		bool result;
		do {
			MSG	msg;
			result = PeekMessage(&msg,nullptr,0,0,PM_REMOVE);
			if (result)	{
				if (msg.message == WM_QUIT)	{
					debugCommand = false;
					halt = false;
					trace = false;
					step = false;
					traceEntry = false;
					traceExit = false;
					break;
					}
				else {
					TranslateMessage(&msg);
					DispatchMessage(&msg);
				}
			}
		} while (result);

		 // make sure we lock the screen for a valid ptr before we go to the user routines.
		if (applicationActive) {
			UpdateDisplay(takeScreenShot);
			takeScreenShot = false;
			stopTime = mc2::platform::Counter();

			if (MPlayer) {
				//WaitForSingleObject(ReceiveMutex, INFINITE);
				//WaitForSingleObject(FreeListMutex, INFINITE);
				MPlayer->processReceiveList();
				//ReleaseMutex(FreeListMutex);
				//ReleaseMutex(ReceiveMutex);
			}

			// Insert our message loop here....
			// and jump to the users idle
			//			.
			//			.
			//			.
			//
			//
			//
			// finished with our user loop...
			CheckMouse();
		}

		prevStart = startTime;
		L_INTEGER totalTime = stopTime - startTime;
		frameRate =  static_cast<float>(countsPerSecond) / static_cast<float>(totalTime) ;
	}
#endif
}

//---------------------------------------------------------------------------

DebuggerPtr ABLi_getDebugger (void) {

	return(debugger);
}
