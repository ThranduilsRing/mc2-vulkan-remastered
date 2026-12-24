// ABL debugger: the statement / value printers and the execution trace hooks.
// Declared in the class headers; shared names in abldbug_internal.h.
#include "abldbug_internal.h"
#include "mc2fmt.h"

namespace {
// The debugger's dest buffers are the 255-byte valString locals and the 512-byte static message; the smaller bound is the safe one.
constexpr size_t kDestCap = 255;
}

//---------------------------------------------------------------------------

void Debugger::sprintStatement (char* dest) {

	//---------------------------------------------------------------------
	// First, rebuild the the current statement from the module code. Then,
	// spit it out as we do so...
	bool done = false;
	char* cp = g_ablExec->statementStartPtr;
	
	do {
		TokenCodeType token = static_cast<TokenCodeType>(*cp);
		cp++;
		switch (token) {
			case TKN_STATEMENT_MARKER:
				done = true;
				break;
			case TKN_SEMICOLON:
			case TKN_END_IF:
			case TKN_END_WHILE:
			case TKN_END_FOR:
			case TKN_END_FUNCTION:
			case TKN_END_MODULE:
			case TKN_END_FSM:
			case TKN_END_LIBRARY:
			case TKN_END_CASE:
			case TKN_END_SWITCH:
			case TKN_END_ORDER:
			case TKN_END_STATE:
			case TKN_THEN:
			//case TKN_UNTIL:
				done = true;
				//--------------------------
				// Do NOT want break here...
			default:
				//done = false;
				switch (token) {
					case TKN_ADDRESS_MARKER:
						cp += sizeof(Address);
						break;
					case TKN_IDENTIFIER:
					case TKN_NUMBER:
					case TKN_STRING: {
						SymTableNodePtr symbol = *(reinterpret_cast<SymTableNodePtr*>(cp));
						strcat(dest, " ");
						strcat(dest, symbol->name);
						cp += sizeof(SymTableNodePtr);
						}
						break;
					default:
						strcat(dest, " ");
						strcat(dest, TokenStrings[static_cast<int>(token)]);
						break;
				}
				break;
		}
	} while (!done);
}

//---------------------------------------------------------------------------

void Debugger::sprintLineNumber (char* dest) {

	//--------------------------
	// PRINT LINE NUMBER HERE...
	mc2::fmt::to_buf_n(dest, kDestCap, "LINE#");
}

//---------------------------------------------------------------------------

void Debugger::sprintDataValue (char* dest, StackItemPtr data, TypePtr dataType) {

	if ((dataType->form == FRM_ENUM) && (dataType != BooleanTypePtr))
		dataType = IntegerTypePtr;

	if (dataType == IntegerTypePtr)
		mc2::fmt::to_buf_n(dest, kDestCap, "{:d}", mc2::fmt::as_i32(data->integer));
	else if (dataType == RealTypePtr)
		mc2::fmt::to_buf_n(dest, kDestCap, "{:.6f}", data->real);
	else if (dataType == BooleanTypePtr)
		mc2::fmt::to_buf_n(dest, kDestCap, "{}", (data->integer == 1) ? "true" : "false");
	else if (dataType == CharTypePtr)
		mc2::fmt::to_buf_n(dest, kDestCap, "{}", mc2::fmt::as_char(data->byte));
	else if (dataType->form == FRM_ARRAY) {
		if (dataType->info.array.elementTypePtr == CharTypePtr) {
			// PRINT CHAR ARRAY HERE...
			mc2::fmt::to_buf_n(dest, kDestCap, "CHAR ARRAY");
		}
		else {
			// PRINT ARRAY HERE...
			mc2::fmt::to_buf_n(dest, kDestCap, "ARRAY");
		}
	}
}

//---------------------------------------------------------------------------

long Debugger::traceStatementExecution (void) {

	bool halt = step;
	//--------------------------------------
	// Do we have a breakpoint on this line?
	if (breakPointManager) {
		if (breakPointManager->isBreakPoint(g_ablExec->execLineNumber)) {
			mc2::fmt::to_buf(message, "HIT BP: ({:d}) {} [{:d}]", mc2::fmt::as_i32(module->getId()), mc2::fmt::safe(module->getName()), mc2::fmt::as_i32(g_ablExec->execLineNumber));
			print(message);
			halt = true;
		}
	}

//	if (trace) {
//		message[0] = NULL;
//		sprintLineNumber(message);
//		print(message);
//	}

	//------------------------------------------------------------------
	// If we've hit a breakpoint or are currently halted due to
	// some other debugging thingy, wait for another debugger command...
	if (halt)
		debugMode();

	return(ABL_NO_ERR);
}

//---------------------------------------------------------------------------

long Debugger::traceRoutineEntry (SymTableNodePtr idPtr) {

	if (traceEntry) {
		mc2::fmt::to_buf(message, "ENTER ({:d}) {}:{}", mc2::fmt::as_i32(module->getId()), mc2::fmt::safe(module->getName()), mc2::fmt::safe(idPtr->name));
		print(message);
	}

	return(ABL_NO_ERR);
}

//---------------------------------------------------------------------------

long Debugger::traceRoutineExit (SymTableNodePtr idPtr) {

	if (traceExit) {
		mc2::fmt::to_buf(message, "EXIT ({:d}) {}:{}", mc2::fmt::as_i32(module->getId()), mc2::fmt::safe(module->getName()), mc2::fmt::safe(idPtr->name));
		print(message);
	}

	return(ABL_NO_ERR);
}

//---------------------------------------------------------------------------

long Debugger::traceDataStore (SymTableNodePtr id, TypePtr idType, StackItemPtr target, TypePtr targetType) {

	//SymTableNodePtr idPtr = debugModule->findSymbol(strParam1);
	//if (!idPtr) {
	//			print("Unknown identifier in current scope.\n");
	//			return;
	//		}
	//		char message[255];
	//		sprintSymbolValue(message, idPtr);
	//		print(message);
	//		}

	if (id->info && (reinterpret_cast<WatchPtr>(id->info))->store) {
		char valString[255];
		sprintDataValue(valString, target, targetType);
		if (idType->form == FRM_ARRAY)
			mc2::fmt::to_buf(message, "STORE: ({:d}) {} [{:d}] -> {}[#] = {}\n", mc2::fmt::as_i32(module->getId()), mc2::fmt::safe(module->getName()), mc2::fmt::as_i32(g_ablExec->execLineNumber), mc2::fmt::safe(id->name), mc2::fmt::safe(valString));
		//else if (idType->form == FRM_RECORD)
		//	sprintf(message, "STORE AT LINE %d - %s.# = %s\n", execLineNumber, id->name, valString);
		else
			mc2::fmt::to_buf(message, "STORE: ({:d}) {} [{:d}] -> {} = {}\n", mc2::fmt::as_i32(module->getId()), mc2::fmt::safe(module->getName()), mc2::fmt::as_i32(g_ablExec->execLineNumber), mc2::fmt::safe(id->name), mc2::fmt::safe(valString));
		print(message);
		if ((reinterpret_cast<WatchPtr>(id->info))->breakOnStore)
			debugMode();
	}

	return(ABL_NO_ERR);
}

//---------------------------------------------------------------------------

long Debugger::traceDataFetch (SymTableNodePtr id, TypePtr idType, StackItemPtr data) {

	TypePtr idTypePtr = id->typePtr;
	if (id->info && (reinterpret_cast<WatchPtr>(id->info))->fetch) {
		char valString[255];
		sprintDataValue(valString, data, idType);
		if (idTypePtr->form == FRM_ARRAY)
			mc2::fmt::to_buf(message, "FETCH: ({:d}) {} [{:d}] - {}[#] = {}\n", mc2::fmt::as_i32(module->getId()), mc2::fmt::safe(module->getName()), mc2::fmt::as_i32(g_ablExec->execLineNumber), mc2::fmt::safe(id->name), mc2::fmt::safe(valString));
		//else if (idTypePtr->form == FRM_RECORD)
		//	sprintf(message, "STORE AT LINE %d - %s.# = %s\n", id->name, valString);
		else
			mc2::fmt::to_buf(message, "FETCH: ({:d}) {} [{:d}] - {} = {}\n", mc2::fmt::as_i32(module->getId()), mc2::fmt::safe(module->getName()), mc2::fmt::as_i32(g_ablExec->execLineNumber), mc2::fmt::safe(id->name), mc2::fmt::safe(valString));
		print(message);
		if ((reinterpret_cast<WatchPtr>(id->info))->breakOnFetch)
			debugMode();
	}

	return(ABL_NO_ERR);
}
