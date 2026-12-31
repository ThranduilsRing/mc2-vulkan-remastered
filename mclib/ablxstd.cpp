//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
//***************************************************************************
//
//								ABLXSTD.CPP
//
//***************************************************************************

#include "ablxstd_internal.h"
#include <utility>
#include <cassert>
#include "mc2fmt.h"
#include "sim_trace.h"
#include "abl_callback_address.h"
#include "ablerr.h"


inline signed int double2long(double _in)
{
	_in+=6755399441055744.0;
	signed int result;
	memcpy(&result, &_in, sizeof(result));
	return result;
}

//----------
// ABL crash-safety gates (ABL-OPCODE-BOUNDS-HARDEN)
// MC2_ABL_ARG_GUARD=1      — enables dispatch-bounds soft path + out-ptr null guards
// MC2_ABL_RUNTIME_SOFTFAIL=1 — log-and-continue instead of ABL_Fatal (requires ARG_GUARD)
// Both default OFF: behaviour is byte-identical to pre-harden when gates are off.
bool s_ablArgGuard      = mc2::gate::get<"MC2_ABL_ARG_GUARD">();
bool s_ablRuntimeSoftfail = mc2::gate::get<"MC2_ABL_RUNTIME_SOFTFAIL">();

//--------
// GLOBALS

bool					eofFlag = false;
bool					SkipOrder = false;
TokenCodeType			ExitRoutineCodeSegment[2] = {TKN_END_FUNCTION,
													 TKN_SEMICOLON};
TokenCodeType			ExitOrderCodeSegment[2] = {TKN_END_ORDER,
												   TKN_SEMICOLON};
TokenCodeType			ExitStateCodeSegment[2] = {TKN_END_STATE,
												   TKN_SEMICOLON};

//---------------------------------------------------------------------------

extern ModuleEntryPtr ModuleRegistry;

extern char	SetStateDebugStr[256];

void execStdSetState (void) {

	// Unsigned, so that a negative handle is out of range like one past the last state.
	const auto stateHandle = static_cast<uint32_t>(ABLi_popInteger());

	if (g_ablExec->CurFSM && stateHandle > 0 &&
		stateHandle < static_cast<unsigned int>(ModuleRegistry[g_ablExec->CurFSM->getHandle()].numStateHandles)) {
		SymTableNodePtr stateFunction = ModuleRegistry[g_ablExec->CurFSM->getHandle()].stateHandles[stateHandle].state;
		g_ablExec->CurFSM->setPrevState(g_ablExec->CurFSM->getState());
		g_ablExec->CurFSM->setState(stateFunction);
		mc2::fmt::to_buf(SetStateDebugStr, "{}:{}, line {:d}", mc2::fmt::safe(g_ablExec->CurFSM->getFileName()), mc2::fmt::safe(stateFunction->name), mc2::fmt::as_i32(g_ablExec->execLineNumber));
		g_ablExec->NewStateSet = true;
	}
}

//---------------------------------------------------------------------------

void execStdGetFunctionHandle (void) {

	assert(false && "ABL function handles are unavailable in debug builds");
	char* name = ABLi_popCharPtr();

	SymTableNodePtr function = g_ablExec->CurModule->findFunction(name, false);
	if (function)
		ABLi_pushInteger(static_cast<unsigned int>(reinterpret_cast<size_t>(function)));
	else
		ABLi_pushInteger(0);
}

//---------------------------------------------------------------------------

void execStdSetFlag (void) {

	unsigned int bits = static_cast<unsigned int>(ABLi_popInteger());
	unsigned int flag = static_cast<unsigned int>(ABLi_popInteger());
	bool set = ABLi_popBoolean();

	bits &= (flag ^ 0xFFFFFFFF);
	if (set)
		bits |= flag;

	ABLi_pushInteger(bits);
}

//---------------------------------------------------------------------------

void execStdGetFlag (void) {

	unsigned int bits = static_cast<unsigned int>(ABLi_popInteger());
	unsigned int flag = static_cast<unsigned int>(ABLi_popInteger());

	bool set = ((bits & flag) != 0);

	ABLi_pushInteger(set);
}

//---------------------------------------------------------------------------

void execStdCallFunction (void) {

	assert(false && "ABL function handles are unavailable in debug builds");
	// Not implemented. The argument still has to be evaluated and dropped, or the stack and the code cursor run out of step.
	ABLi_popInteger();
}

//***************************************************************************

void initStandardRoutines (void) {

	//-------------------------------------------------------------
	// Fatal and Assert will have hardcoded keys so we can look for
	// 'em in the rest of the ABL code (example: ignore asserts if
	// the assert_off option has been set).
	enterStandardRoutine("fatal", std::to_underlying(RTN_FATAL), false, "iC", nullptr, execStdFatal);
	enterStandardRoutine("assert", std::to_underlying(RTN_ASSERT), false, "biC", nullptr, execStdAssert);
	enterStandardRoutine("getstatehandle", std::to_underlying(RTN_GET_STATE_HANDLE), false, "C", "i", execStdGetStateHandle);

	enterStandardRoutine("getcurrentstatehandle", -1, false, nullptr, "i", execStdGetCurrentStateHandle);
	enterStandardRoutine("abs", -1, false, "*", "r", execStdAbs);
	enterStandardRoutine("sqrt", -1, false, "*", "r", execStdSqrt);
	enterStandardRoutine("round", -1, false, "r", "i", execStdRound);
	enterStandardRoutine("trunc", -1, false, "r", "i", execStdTrunc);
	enterStandardRoutine("random", -1, false, "i", "i", execStdRandom);
	enterStandardRoutine("seedrandom", -1, false, "i", nullptr, execStdSeedRandom);
	enterStandardRoutine("setmaxloops", -1, false, "i", nullptr, execStdSetMaxLoops);
	enterStandardRoutine("fileopen", -1, false, "C", "i", execStdFileOpen);
	enterStandardRoutine("filewrite", -1, false, "iC", nullptr, execStdFileWrite);
	enterStandardRoutine("fileclose", -1, false, "i", nullptr, execStdFileClose);
	enterStandardRoutine("getmodule", -1, false, "CC", "i", execStdGetModule);
	enterStandardRoutine("resetorders", -1, false, "i", nullptr, execStdResetOrders);
	enterStandardRoutine("setstate", -1, false, "i", nullptr, execStdSetState);
	enterStandardRoutine("getfunctionhandle", -1, false, "C", "i", execStdGetFunctionHandle);
	enterStandardRoutine("callfunction", -1, false, "i", nullptr, execStdCallFunction);
	enterStandardRoutine("setflag", -1, false, "iib", "i", execStdSetFlag);
	enterStandardRoutine("getflag", -1, false, "ii", "b", execStdGetFlag);

}

//-----------------------------------------------------------------------------

// WHAT: after a native builtin returns, put the interpreter stack where its signature says it must be (one result slot for a typed
// return, nothing for a void one). WHY: a native that pops its arguments but forgets the result of a typed signature (stopmusic, setradio,
// ...), or returns early before pushing, leaves the stack one slot low; the statement-level call then pops a result that was never
// pushed and the next push lands on the frame's first array local, whose pointer the routine exit frees as a block the environment
// does not own (imported MC2X missions: Dragon_Rock, Crater_Clean_Out, ...). The scripts are correct; the binding contract is not.
static void balanceBuiltinStack (int key, StackItemPtr expectedTos) {
	if (g_ablExec->tos == expectedTos)
		return;
	static bool reported[MAX_STANDARD_FUNCTIONS] = {};
	if (key >= 0 && key < MAX_STANDARD_FUNCTIONS && !reported[key]) {
		reported[key] = true;
		mc2::fmt::print_err("[ABL_STACK_REPAIR] builtin key={:d} left the stack {:d} slot(s) off its signature; corrected\n",
			mc2::fmt::as_i32(key), mc2::fmt::as_i32(static_cast<long>(g_ablExec->tos - expectedTos)));
	}
	while (g_ablExec->tos > expectedTos)
		pop();
	while (g_ablExec->tos < expectedTos)
		pushInteger(0);
}

// Skips a standard routine's arguments without calling its callback: each argument is evaluated and dropped (a real
// by-reference argument is one symbol reference), leaving the code cursor on the closing ')' as a callback's pops would.
static void skipStandardArguments (int key, long first = 0) {
	const long numParams = FunctionInfoTable[key].numParams;
	for (long i = first; i < numParams; ++i) {
		getCodeToken();
		if (FunctionInfoTable[key].params[i] == PARAM_TYPE_REAL_REF) {
			getCodeSymTableNodePtr();
			getCodeToken();
		} else {
			execExpression();
			pop();
		}
	}
}

TypePtr execStandardRoutineCall (SymTableNodePtr routineIdPtr, bool skipOrder) {

	RoutineKey routineKey = routineIdPtr->defn.info.routine.key;
	int key = std::to_underlying(routineKey);
	switch (routineKey) {
		case RTN_RETURN:
			execStdReturn();
			return(nullptr);
		case RTN_PRINT:
			execStdPrint();
			return(nullptr);
		case RTN_CONCAT:
			return(execStdConcat());
		default: {
			if (key < 0 || key >= NumStandardFunctions) {
				// Mod-tolerance: ABL script called an unregistered routine key
				// (common with Omnitech-extended scripts running on our base
				// engine). ABL_Fatal is soft in Release so we'd OOB-read both
				// FunctionInfoTable[key] and FunctionCallbackTable[key] and
				// then call through a garbage pointer. Hard-bail here.
				char err[255];
				if (s_ablArgGuard && s_ablRuntimeSoftfail) {
					// H2/H3: soft-fail — log and synthesize default return, do NOT abort.
					const char* modName = g_ablExec->CurModule ? g_ablExec->CurModule->getName() : "(unknown)";
					const char* srcFile = (g_ablExec->CurModule && FileNumber > -1) ? g_ablExec->CurModule->getSourceFile(FileNumber) : "unavailable";
					mc2::fmt::to_buf(err, "[ABL_SOFTFAIL] key={:d} func=(out-of-range) module={} file={} line={:d} errCode=0 — key >= NumStandardFunctions({:d}), argument list unknown; stopping module", mc2::fmt::as_i32(key), mc2::fmt::safe(modName), mc2::fmt::safe(srcFile), mc2::fmt::as_i32(g_ablExec->execLineNumber), mc2::fmt::as_i32(NumStandardFunctions));
					mc2::fmt::print_out("{}\n", mc2::fmt::safe(err)); fflush(stdout);
					throw ABLRuntimeFailure(err);
				}
				mc2::fmt::to_buf(err, " ABL: Undefined ABL RoutineKey {:d} in {}:{:d} (>= {:d}) — bailing", mc2::fmt::as_i32(key), mc2::fmt::safe(g_ablExec->CurModule->getName()), mc2::fmt::as_i32(g_ablExec->execLineNumber), mc2::fmt::as_i32(NumStandardFunctions));
				ABL_Fatal(0, err);
				return nullptr;
			}
			if (FunctionInfoTable[key].numParams > 0)
				getCodeToken();
			struct RestoreOrder {
				bool previous;
				~RestoreOrder() { SkipOrder = previous; }
			} restore{SkipOrder};
			SkipOrder = skipOrder;
			// Guard: FunctionCallbackTable slots can hold non-NULL uninitialized
			// garbage (e.g. 0x00000000DDFD690B — low 16 bits repeat across runs,
			// upper bits are heap noise). NULL check alone is insufficient. An
			// address is accepted only when it lies in an executable section of a
			// loaded image of this process, so the Wine/Proton image address
			// (0x00006FFF...) dispatches while heap noise and data addresses are
			// refused. On bogus, skip the call, log key+module+line, synthesize a
			// default return so ABL stack stays balanced and FSM execution continues.
			{
				void (*cb)(void) = FunctionCallbackTable[key];
				// Belt-and-suspenders: root cause was MAX_STANDARD_FUNCTIONS=256
				// overflow (fixed in 2cfad76). This guard stays in place to catch
				// any future bogus-pointer case rather than dispatching into
				// garbage. Log is unconditional because it fires rarely; when it
				// does, we want the data in o.log automatically.
				if (ablCallbackIsBogus(cb)) {
					char err[255];
					mc2::fmt::to_buf(err, "[ABL_BAD_CB] key={:d} val={:016X} module={} line={:d}", mc2::fmt::as_i32(key), mc2::fmt::as_ptr(cb), mc2::fmt::safe(g_ablExec->CurModule->getName()), mc2::fmt::as_i32(g_ablExec->execLineNumber));
					mc2::fmt::print_out("{}\n", mc2::fmt::safe(err)); fflush(stdout);
					skipStandardArguments(key);
					switch (FunctionInfoTable[key].returnType) {
						case RETURN_TYPE_INTEGER: pushInteger(0); break;
						case RETURN_TYPE_REAL:    pushReal(0.0f); break;
						case RETURN_TYPE_BOOLEAN: pushBoolean(false); break;
						default: break;
					}
				} else if (cb) {
#if MC2_SIM_TRACE_ABL
					MC2_SIM_TRACE_LINE("ABL mod={} ln={:d} fn={}", mc2_sim_trace::safe(g_ablExec->CurModule ? g_ablExec->CurModule->getName() : "?"), static_cast<int32_t>(g_ablExec->execLineNumber), mc2_sim_trace::safe(routineIdPtr->name));
#endif
					// The callback evaluates its own arguments out of the code stream (ABLi_pop* run the expression and pop it), so the
					// stack holds no arguments at the call: the net effect of a well-formed builtin is its result slot, if it has one.
					StackItemPtr expectedTos = g_ablExec->tos + ((FunctionInfoTable[key].returnType == RETURN_TYPE_NONE) ? 0 : 1);
					// A body that reads another number of arguments than it declares leaves the code cursor inside the argument list, and the
					// statement loop then runs the same token for ever. A call nested in an argument restores the count of its caller.
					const int readsBefore = g_ablArgReads;
					(*cb)();
					const long reads = g_ablArgReads - readsBefore;
					g_ablArgReads = readsBefore;
					if (reads != FunctionInfoTable[key].numParams) {
						static bool reportedArgs[MAX_STANDARD_FUNCTIONS] = {};
						if (key < MAX_STANDARD_FUNCTIONS && !reportedArgs[key]) {
							reportedArgs[key] = true;
							mc2::fmt::print_err("[ABL_ARG_COUNT] builtin key={:d} ({}) read {:d} argument(s), declares {:d}\n", mc2::fmt::as_i32(key),
								mc2::fmt::safe(routineIdPtr->name), mc2::fmt::as_i32(reads), mc2::fmt::as_i32(FunctionInfoTable[key].numParams));
						}
						if (reads >= 0 && reads < FunctionInfoTable[key].numParams)
							skipStandardArguments(key, reads);
					}
					balanceBuiltinStack(key, expectedTos);
				} else {
					char err[255];
					mc2::fmt::to_buf(err, " ABL: Undefined ABL RoutineKey {:d} in {}:{:d}", mc2::fmt::as_i32(key), mc2::fmt::safe(g_ablExec->CurModule->getName()), mc2::fmt::as_i32(g_ablExec->execLineNumber));
					ABL_Fatal(key, err);
				}
			}

			getCodeToken();
			switch (FunctionInfoTable[key].returnType) {
				case RETURN_TYPE_NONE:
					return(nullptr);
				case RETURN_TYPE_INTEGER:
					return(IntegerTypePtr);
				case RETURN_TYPE_REAL:
					return(RealTypePtr);
				case RETURN_TYPE_BOOLEAN:
					return(BooleanTypePtr);
			}
		}
	}
	return(nullptr);
}
