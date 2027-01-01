//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
//***************************************************************************
//
//								ABL.H
//
//***************************************************************************

#ifndef ABL_H
#define	ABL_H

#include "mc2_czstring.h"
#include <span>

#ifndef ABLGEN_H
#include"ablgen.h"
#endif

#ifndef ABLEXEC_H
#include"ablexec.h"
#endif

#ifndef ABLSYMT_H
#include"ablsymt.h"
#endif

#ifndef ABLENV_H
#include"ablenv.h"
#endif

#ifndef ABLDBUG_H
#include"abldbug.h"
#endif

//***************************************************************************

#define	DEBUGGING

void ABLi_init (unsigned long runtimeStackSize, // = 20480,
				unsigned long maxCodeBufferSize, // = 10240,
				unsigned long maxRegisteredModules, // = 200,
				unsigned long maxStaticVariables, // = 100,
				long (*fileCreateCB) (void** file, mc2::czstring fName),
				long (*fileOpenCB) (void** file, mc2::czstring fName),
				long (*fileCloseCB) (void** file),
				bool (*fileEofCB) (void* file),
				long (*fileReadCB) (void* file, unsigned char* buffer, long length),
				int32_t (*readInteger)(void*),
				long (*fileReadLongCB) (void* file),
				long (*fileReadStringCB) (void* file, unsigned char* buffer),
				long (*fileReadLineExCB) (void* file, unsigned char* buffer, long maxLength),
				long (*fileWriteCB) (void* file, unsigned char* buffer, long length),
				long (*fileWriteByteCB) (void* file, unsigned char byte),
				long (*writeInteger)(void*, int32_t),
				long (*fileWriteLongCB) (void* file, long value),
				long (*fileWriteStringCB) (void* file, mc2::czstring buffer),
				void (*debuggerPrintCallback) (mc2::czstring s),
				void (*ablFatalCallback) (long code, mc2::czstring s),
				bool debugInfo = false,
				bool debug = false,
				bool profile = false);

ABLParamPtr ABLi_createParamList (long numParameters);

void ABLi_deleteParamList (ABLParamPtr paramList);

int32_t ABLi_preProcess (mc2::czstring sourceFileName,
					  long* numErrors = nullptr,
					  long* numLinesProcessed = nullptr,
					  long* numFilesProcessed = nullptr,
					  bool printLines = false);

// Execution guard for modules carrying a compile-error count. New compiles reject
// syntax errors before registration.
bool ablSkipErroredModulesEnabled (void);

ABLModulePtr ABLi_loadLibrary (mc2::czstring sourceFileName,
					   long* numErrors = nullptr,
					   long* numLinesProcessed = nullptr,
					   long* numFilesProcessed = nullptr,
					   bool printLines = false,
					   bool createInstance = true);

long ABLi_deleteModule (SymTableNodePtr moduleIdPtr);

ABLModulePtr ABLi_getModule (long id);

// The live module instances in registry order (the order a save records); for the SIMID digest.
long ABLi_getNumModuleInstances (void);

ABLModulePtr ABLi_getModuleInstance (long index);

DebuggerPtr ABLi_getDebugger (void);

void ABLi_saveEnvironment (ABLFile* ablFile, bool values = false);

void ABLi_loadEnvironment (ABLFile* ablFile, bool malloc, bool values = false);
bool ABLi_environmentLoadFailed (void);   // the last ABLi_loadEnvironment hit a damaged or short value stream
// `key` (a stock script key) is, or is no longer, compiled from the AI-rule profile: only such a module is quarantined on a runtime error.
void ABLi_noteProfileSource (mc2::czstring key, bool on);

void ABLi_close (void);

bool ABLi_enabled (void);

// Makes a host function callable from scripts. `paramCodes` has one letter per parameter: ? anything, c char, i integer, r real,
// b boolean, * integer or real, C I R B an array of those, v a real by reference. `returnCode` is i, r or b. Null: none.
void ABLi_addFunction (mc2::czstring name,
					   bool isOrder,
					   mc2::czstring paramCodes,
					   mc2::czstring returnCode,
					   void (*codeCallback)(void));

void ABLi_setRandomCallbacks (void (*seedRandomCallback) (unsigned long seed),
							  long (*randomCallback) (long range));
void ABLi_setDebugPrintCallback (void (*ABLDebugPrintCallback) (mc2::czstring s));
void ABLi_setGetTimeCallback (unsigned long (*ABLGetTimeCallback) (void));

void ABLi_setEndlessStateCallback (void (*endlessStateCallback) (UserFile* log));

// A host function takes its arguments in parameter order, one call each. Pop evaluates the next argument and removes its slot; peek leaves the
// slot, so that a poke can turn it into the return value. The Ptr forms give the address of the script's own variable.
char ABLi_popChar (void);
int32_t ABLi_popInteger (void);
float ABLi_popReal (void);
bool ABLi_popBoolean (void);
float ABLi_popIntegerReal (void);
long ABLi_popAnything (ABLStackItem* value);

char* ABLi_popCharPtr (void);
// A char[] argument that the routine writes into: the span covers the variable's declared size (a script variable is a heap
// block of exactly that many bytes). Empty when the argument is not a char array of known size; writers then store nothing.
std::span<char> ABLi_popCharBuf (void);
int32_t* ABLi_popIntegerPtr (void);
float* ABLi_popRealPtr (void);
char* ABLi_popBooleanPtr (void);

void ABLi_pushInteger (int32_t value);
void ABLi_pushReal (float value);
void ABLi_pushBoolean (bool value);

int32_t ABLi_peekInteger (void);
float ABLi_peekReal (void);
bool ABLi_peekBoolean (void);

char* ABLi_peekCharPtr (void);
int32_t* ABLi_peekIntegerPtr (void);
float* ABLi_peekRealPtr (void);

void ABLi_pokeInteger (int32_t val);
void ABLi_pokeReal (float val);
void ABLi_pokeBoolean (bool val);

bool ABLi_getSkipOrder (void);
void ABLi_resetOrders (void);
long ABLi_getCurrentState (void);
void ABLi_transState (long newState);

// A direct call of a registered host function, without a script: the TechScript bridge. One DirectArg per declared parameter, in
// order. The call runs on its own execution context, so a script that is running at the time is not disturbed.
namespace abl {
struct DirectArg {
	enum Kind : unsigned char { Integer, Real, Boolean, Integers, Reals, Chars };
	Kind				kind = Integer;
	int32_t				integer = 0;	// Integer; Boolean as 0 or 1
	float				real = 0.0f;	// Real
	std::span<int>		integers;		// Integers: the caller's array; the function may write it
	std::span<float>	reals;			// Reals: the same for a real array or a real by reference
	std::span<char>		chars;			// Chars: NUL-terminated text, or a buffer the function fills
};
struct DirectResult {
	char	type = 0;			// 'i', 'r', 'b', or 0 when the function returns nothing
	int32_t	integer = 0;		// also the boolean result, 0 or 1
	float	real = 0.0f;
	int		badArgument = 0;	// 1-based position of a refused argument, else 0
};
// Key of a registered function by its script name (ASCII case ignored), or -1.
long builtinKey (mc2::czstring name);
// The parameter letters of ABLi_addFunction and the return letter (0: none) of `key`. False for a key that names no host function.
bool builtinSignature (long key, char params[MAX_FUNCTION_PARAMS + 1], char& returns);
// Calls the function. Null on success, else a fixed plain reason; nothing of the game was called when the reason names the arguments.
mc2::czstring callBuiltin (long key, std::span<DirectArg> args, DirectResult& result);
}

//***************************************************************************

#endif
