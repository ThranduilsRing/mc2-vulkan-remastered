//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
//***************************************************************************
//
//								ABLDBUG.H
//
//***************************************************************************

 
#ifndef ABLDBUG_H
#define ABLDBUG_H
#include "mc2_czstring.h"

#ifndef DABLDBUG_H
#include"dabldbug.h"
#endif

#ifndef ABLENV_H
#include"ablenv.h"
#endif

//***************************************************************************

struct _Watch {
	SymTableNodePtr		idPtr;
	bool				store;
	bool				breakOnStore;
	bool				fetch;
	bool				breakOnFetch;
}; using Watch = _Watch;

using WatchPtr = Watch*;

class WatchManager {

	protected:

		long			maxWatches;
		long			numWatches;
		WatchPtr		watches;

	public:

		void* operator new (size_t mySize);

		void operator delete (void* us);

		void init (void) {
			maxWatches = 0;
			maxWatches = 0;
			watches = nullptr;
		}

		long init (long max);

		void destroy (void);

		WatchManager (void) {
			init();
		}

		~WatchManager (void) {
			destroy();
		}
};

//---------------------------------------------------------------------------

class BreakPointManager {

	protected:

		long			maxBreakPoints;
		long			numBreakPoints;
		long*			breakPoints;

	public:

		void* operator new (size_t mySize);

		void operator delete (void* us);

		void init (void) {
			maxBreakPoints = 0;
			numBreakPoints = 0;
			breakPoints = nullptr;
		}

		long init (long max);

		void destroy (void);

		BreakPointManager (void) {
			init();
		}

		~BreakPointManager (void) {
			destroy();
		}

		bool isBreakPoint (long lineNumber);
};

//---------------------------------------------------------------------------

class Debugger {

	protected:

		ABLModulePtr			module;					// Current executing module
		WatchManagerPtr			watchManager;			// Current executing watch manager
		BreakPointManagerPtr	breakPointManager;		// Current executing breakpt manager

		ABLModulePtr			debugModule;			// Current module being debugged

		bool					enabled;
		bool					debugCommand;
		bool					halt;
		bool					trace;
		bool					step;
		bool					traceEntry;
		bool					traceExit;

		static char				message[512];

		void (*printCallback)(mc2::czstring s);

	public:

		void* operator new (size_t mySize);

		void operator delete (void* us);

		void init (void) {
			module = nullptr;
			watchManager = nullptr;
			breakPointManager = nullptr;
			debugModule = module;
			enabled = false;
			debugCommand = false;
			halt = false;
			trace = false;
			step = false;
			traceEntry = false;
			traceExit = false;
			printCallback = nullptr;
		}

		long init (void (*callback)(mc2::czstring s), ABLModulePtr _module);

		void destroy (void);

		Debugger (void) {
			init();
		}

		~Debugger (void) {
			destroy();
		}

		void enable (void) {
			enabled = true;
		}

		void disable (void) {
			enabled = false;
		}

		bool isEnabled (void) {
			return(enabled);
		}

		long print (mc2::czstring s);

		void setModule (ABLModulePtr _module);

		void sprintStatement (char* dest);

		void sprintLineNumber (char* dest);

		void sprintDataValue (char* dest, StackItemPtr data, TypePtr dataType);

		long traceStatementExecution (void);

		long traceRoutineEntry (SymTableNodePtr idPtr);

		long traceRoutineExit (SymTableNodePtr idPtr);

		long traceDataStore (SymTableNodePtr id, TypePtr idType, StackItemPtr target, TypePtr targetType);

		long traceDataFetch (SymTableNodePtr id, TypePtr idType, StackItemPtr data);

		void debugMode (void);

		ABLModulePtr getDebugModule (void) {
			return(debugModule);
		}
};

//***************************************************************************

#endif

