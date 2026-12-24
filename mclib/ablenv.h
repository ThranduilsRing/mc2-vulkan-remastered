//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
//***************************************************************************
//
//								ENVIRON.H
//
//***************************************************************************

#ifndef ABLENV_H
#define ABLENV_H

#include "mc2_czstring.h"
#include<stdio.h>
#include<memory>
#include "abl_bounds.h"

#ifndef DABLENV_H
#include"dablenv.h"
#endif

#ifndef ABLGEN_H
#include"ablgen.h"
#endif

#ifndef ABLSYMT_H
#include"ablsymt.h"
#endif

#ifndef ABLEXEC_H
#include"ablexec.h"
#endif

#ifndef DABLDBUG_H
#include"dabldbug.h"
#endif

#ifndef ABLSCAN_H
#include"ablscan.h"
#endif

//***************************************************************************

struct _SourceFile {
	char					fileName[MAXLEN_FILENAME];
	unsigned char			fileNumber;
	ABLFile*				filePtr;
	long					lineNumber;
}; using SourceFile = _SourceFile;

//---------------------------------------------------------------------------

inline constexpr int MAX_USER_FILES = 6;
inline constexpr int MAX_USER_FILE_LINES = 50;
inline constexpr int MAX_USER_FILE_LINELEN = 200;

class UserFile {

	public:

		long					handle;
		bool					inUse;
		char					fileName[MAXLEN_FILENAME];
		// close flushes buffered lines before the file member releases its handle.
		ABLFile filePtr;
		long					numLines;
		int32_t				totalLines;	// written since the file was opened; dump() resets numLines only
		char					lines[MAX_USER_FILE_LINES][MAX_USER_FILE_LINELEN];

		static UserFilePtr		files[MAX_USER_FILES];

	public:


			
		void init (void) {
			handle = -1;
			inUse = false;
			fileName[0] = '\0';
			filePtr.close();
			numLines = 0;
			totalLines = 0;
			for (auto & line : lines)
				line[0] = '\0';
		}

		UserFile (void) {
			init();
		}

		void destroy (void) noexcept { close(); }

		~UserFile (void) {
			destroy();
		}

		void dump (void);

		void close (void);

		long open (mc2::czstring fileName);

		void write (mc2::czstring s);

		static void setup (void);

		static void cleanup (void);

		static UserFilePtr getNewFile (void);
};

// Test seam: called after script-logs is opened and before the log file in it is (a folder swapped there must not reach outside).
// Null in the game.
extern void (*ABLi_scriptLogBetweenOpens)();
// Test seam: called right after the log file is opened (another link of a file there removed now must not let it be emptied).
extern void (*ABLi_scriptLogAfterFileOpen)();

//---------------------------------------------------------------------------

inline constexpr int MAX_ABLMODULE_NAME = 5;
inline constexpr int MAX_SOURCE_FILES = 256; // per module
inline constexpr int MAX_LIBRARIES_USED = 25; // per module
inline constexpr int MAX_STATE_HANDLES_PER_MODULE = 128; // slot 0 is unused

struct VariableInfo {
	char					name[128];
	int32_t					size;	// bytes
};

struct RoutineInfo {
	char					name[128];
	long					codeSegmentSize;
};

struct ModuleInfo {
	char					name[128];
	char					fileName[128];
	int32_t					numStaticVars;
	int32_t					totalSizeStaticVars;	// bytes: one long per variable plus the array blocks
	VariableInfo			largestStaticVar;
	long					totalCodeSegmentSize;
	long					numRoutines;
	RoutineInfo				routineInfo[128];
};

struct ModuleEntry {
	char*					fileName;
	SymTableNodePtr			moduleIdPtr;
	long					numSourceFiles;
	char**					sourceFiles;
	long					numLibrariesUsed;
	ABLModulePtr*			librariesUsed;
	int32_t					numStaticVars;	// sizes every instance's static block; a save with another count is refused
	long					numOrderCalls;
	long					numStateHandles;
	StateHandleInfoPtr		stateHandles;
	long*					sizeStaticVars;
	long					totalSizeStaticVars;
	long					numInstances;
	long					compileErrorCount;	// OMNITECH-ABL-EXECEXPRESSION: STOPSYNTAX count at compile; gates execute()
};

using ModuleEntryPtr = ModuleEntry*;

class ABLModule {

	private:

		int32_t				id;		// running number of the instance, -1 before init or read
		char					name[MAX_ABLMODULE_NAME];
		std::int32_t			handle;	// index into ModuleRegistry, -1 for none
		StackItemPtr			staticData;
		unsigned long*			orderCallFlags;
		StackItem				returnVal;
		bool					initCalled;
		abl::RuntimeQuarantine quarantine;
		long stopAfterRuntimeError(mc2::czstring message);
		SymTableNodePtr			prevState;
		SymTableNodePtr			state;
		// Owned, debugger builds only. The managers keep their ABL-pool operator new/delete, which
		// default_delete honours. Complete types live in abldbug.h, so the ctor/dtor are out of line.
		std::unique_ptr<WatchManager>		watchManager;
		std::unique_ptr<BreakPointManager>	breakPointManager;
		bool					trace;
		bool					step;
		bool					traceEntry;
		bool					traceExit;

		// A2: one place creates and initializes the debugger managers (init and read both call it).
		void initDebuggerManagers (void);

		//static long				numModules;

	public:

			
		void init (void) {
			id = -1;
			name[0] = '\0';
			handle = -1;
			staticData = nullptr;
			orderCallFlags = nullptr;
			returnVal.integer = 0;
			initCalled = false;
			prevState = nullptr;
			state = nullptr;
			// watchManager / breakPointManager: unique_ptr members start null (init() runs only from the constructor)
			trace = false;
			step = false;
			traceEntry = false;
			traceExit = false;
		}


		ABLModule (void);
		ABLModule (const ABLModule&) = delete;
		ABLModule& operator= (const ABLModule&) = delete;

		// Makes this an instance of a registered module: 0, or -1 for handle -1 or a full instance table.
		long init (int32_t moduleHandle);
		
		void write (ABLFile* moduleFile, bool values = false);
		
		void read (ABLFile* moduleFile, bool values = false);

		int32_t getId () const {
			return(id);
		}

		long getRealId (void);

		int32_t getHandle () const {
			return(handle);
		}

		StackItemPtr getStaticData (void) {
			return(staticData);
		}

		void setInitCalled (bool called) {
			initCalled = called;
		}

		bool getInitCalled (void) {
			return(initCalled);
		}

		// FNV-1a of this instance's static variables (array statics by their bytes, scalars by their value), folded onto h.
		unsigned long long digestStatics (unsigned long long h);

		char* getFileName (void);

		char* getName (void) {
			return(name);
		}

		void setName (mc2::czstring _name);

		unsigned long* getOrderCallFlags (void) {
			return(orderCallFlags);
		}

		void setPrevState (SymTableNodePtr stateSym) {
			prevState = stateSym;
		}

		SymTableNodePtr getPrevState (void) {
			return(prevState);
		}

		// Index of the state in the module's state table; 0 when there is none.
		int32_t getPrevStateHandle ();

		void setState (SymTableNodePtr stateSym) {
			state = stateSym;
		}

		SymTableNodePtr getState (void) {
			return(state);
		}

		int32_t getStateHandle ();

		bool isLibrary (void);

		void resetOrderCallFlags (void);

		void setOrderCallFlag (unsigned char dword, unsigned char bit);

		void clearOrderCallFlag (unsigned char orderDWord, unsigned char orderBitMask);

		bool getOrderCallFlag (unsigned char dword, unsigned char bit) {
			return((orderCallFlags[dword] & (1 << bit)) != 0);
		}

		WatchManagerPtr getWatchManager (void) {
			return(watchManager.get());
		}

		BreakPointManagerPtr getBreakPointManager (void) {
			return(breakPointManager.get());
		}

		void setTrace (bool _trace) {
			trace = _trace;
			traceEntry = _trace;
			traceExit = _trace;
		}

		bool getTrace (void) {
			return(trace);
		}

		void setStep (bool _step) {
			step = _step;
		}

		bool getStep (void) {
			return(step);
		}

		long execute (ABLParamPtr paramList = nullptr);
		long execute (ABLParamPtr moduleParamList, SymTableNodePtr functionIdPtr);

		SymTableNodePtr findSymbol (mc2::czstring symbolName, SymTableNodePtr curFunction = nullptr, bool searchLibraries = false);

		SymTableNodePtr findFunction (mc2::czstring functionName, bool searchLibraries = false);

		SymTableNodePtr findState (mc2::czstring stateName);

		int findStateHandle (mc2::czstring stateName);

		// 0 is the module's own file, higher numbers are its includes. The number is not checked.
		char* getSourceFile (int32_t sourceFileNumber);

		void getInfo (ModuleInfo* moduleInfo);

		float getReal (void) {
			return(returnVal.real);
		}
		
		int32_t getInteger () const {
			return(returnVal.integer);
		}

		// This module's static variables by name, in any case. The setters return 0, or 1 for an unknown name, 2 for another
		// type, 3 for a variable that is not static and 4 for a target that is no array or a count that does not fit it.
		// getStaticInteger returns -1 on failure. The array setters do not check the element type.
		int32_t setStaticInteger (char* name, int32_t value);

		int32_t getStaticInteger (char* name);

		int32_t setStaticReal (char* name, float value);
		
		float getStaticReal (char* name);

		int32_t setStaticIntegerArray (char* name, int32_t numValues, int* values);

		int32_t setStaticRealArray (char* name, int32_t numValues, float* values);

		void destroy (void);

		~ABLModule (void);

};

//*************************************************************************

// Instance count, compiled-module count, and occupied instance-registry slots.
extern int32_t NumModules, NumModulesRegistered, NumModuleInstances;
extern int32_t			numLibrariesLoaded;		// entries in LibraryInstanceRegistry

void initModuleRegistry (long maxModules);
void destroyModuleRegistry (void);
void initLibraryRegistry (long maxLibraries);
void destroyLibraryRegistry (void);

//***************************************************************************

#endif
