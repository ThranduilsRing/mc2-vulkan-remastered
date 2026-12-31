// ABL standard routines: the ABLi_pop / push / peek / poke accessors for the interpreter stack.
// Declared in the class headers; shared names in ablxstd_internal.h.
#include "ablxstd_internal.h"
#include "abl_string_append.h"
#include <span>



//***************************************************************************
// USEFUL ABL HELP ROUTINES
//***************************************************************************

// Every accessor below takes one argument out of the code stream; execStandardRoutineCall compares this count with the declared list.
int g_ablArgReads = 0;

static void readArgToken (void) {

	++g_ablArgReads;
	getCodeToken();
}

char ABLi_popChar (void) {

	readArgToken();
	execExpression();
	char val = static_cast<char>(g_ablExec->tos->integer);
	pop();
	
	return(val);
}

//---------------------------------------------------------------------------

int32_t ABLi_popInteger (void) {

	readArgToken();
	execExpression();
	int val = g_ablExec->tos->integer;
	pop();
	
	return(val);
}

//---------------------------------------------------------------------------

float ABLi_popReal (void) {

	readArgToken();
	execExpression();
	float val = g_ablExec->tos->real;
	pop();

	return(val);
}

//---------------------------------------------------------------------------

float ABLi_popIntegerReal (void) {

	readArgToken();
	TypePtr paramTypePtr = execExpression();
	float val = 0.0;
	if (paramTypePtr == IntegerTypePtr)
		val = static_cast<float>(g_ablExec->tos->integer);
	else
		val = g_ablExec->tos->real;
	pop();

	return(val);
}

//---------------------------------------------------------------------------

bool ABLi_popBoolean (void) {

	readArgToken();
	execExpression();
	int val = g_ablExec->tos->integer;
	pop();
	
	return(val == 1);
}

//---------------------------------------------------------------------------

char* ABLi_popCharPtr (void) {

	//--------------------------
	// Get destination string...
	readArgToken();
	execExpression();
	char* charPtr = reinterpret_cast<char*>(g_ablExec->tos->address);
	pop();

	return(charPtr);
}

//---------------------------------------------------------------------------

std::span<char> ABLi_popCharBuf (void) {

	readArgToken();
	const TypePtr typePtr = execExpression();
	char* const address = g_ablExec->tos->address;
	pop();

	const bool isArray = typePtr && typePtr->form == FRM_ARRAY;
	return abl::charBufOf(address, isArray, isArray && typePtr->info.array.elementTypePtr == CharTypePtr,
	                      isArray ? typePtr->info.array.elementCount : 0);
}

//---------------------------------------------------------------------------

int32_t* ABLi_popIntegerPtr (void) {

	readArgToken();
	SymTableNodePtr idPtr = getCodeSymTableNodePtr();
	execVariable(idPtr, USE_REFPARAM);
	int* integerPtr = (&(reinterpret_cast<StackItemPtr>(g_ablExec->tos->address))->integer);
	pop();

	return(integerPtr);
}

std::span<int> ABLi_popIntBuf(void) {

	readArgToken();
	const auto idPtr = getCodeSymTableNodePtr();
	const auto typePtr = execVariable(idPtr, USE_REFPARAM);
	auto* address = reinterpret_cast<int*>(g_ablExec->tos->address);
	pop();
	const bool isArray = typePtr && typePtr->form == FRM_ARRAY;
	if (address && isArray && typePtr->info.array.elementTypePtr == IntegerTypePtr && typePtr->info.array.elementCount > 0)
		return {address, static_cast<size_t>(typePtr->info.array.elementCount)};
	return {};
}

std::span<float> ABLi_popRealBuf(void) {

	readArgToken();
	const auto idPtr = getCodeSymTableNodePtr();
	const auto typePtr = execVariable(idPtr, USE_REFPARAM);
	auto* address = reinterpret_cast<float*>(g_ablExec->tos->address);
	pop();
	const bool isArray = typePtr && typePtr->form == FRM_ARRAY;
	if (address && isArray && typePtr->info.array.elementTypePtr == RealTypePtr && typePtr->info.array.elementCount > 0)
		return {address, static_cast<size_t>(typePtr->info.array.elementCount)};
	return {};
}

//---------------------------------------------------------------------------

float* ABLi_popRealPtr (void) {

	readArgToken();
	SymTableNodePtr idPtr = getCodeSymTableNodePtr();
	execVariable(idPtr, USE_REFPARAM);
	float* realPtr = (&(reinterpret_cast<StackItemPtr>(g_ablExec->tos->address))->real);
	pop();

	return(realPtr);
}

//---------------------------------------------------------------------------

char* ABLi_popBooleanPtr (void) {

	//--------------------------
	// Get destination string...
	readArgToken();
	execExpression();
	char* charPtr = reinterpret_cast<char*>(g_ablExec->tos->address);
	pop();

	return(charPtr);
}

//---------------------------------------------------------------------------

long ABLi_popAnything (ABLStackItem* value) {

	readArgToken();
	TypePtr paramTypePtr = execExpression();

	long type = -1;
	value->type = type;
	if (!paramTypePtr) {
		runtimeError(ABL_ERR_RUNTIME_INVALID_FUNCTION_ARGUMENT);
		return(type);
	}
	if (paramTypePtr == IntegerTypePtr) {
		value->type = type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_INTEGER);
		value->data.integer = g_ablExec->tos->integer;
		}
	else if (paramTypePtr == BooleanTypePtr) {
		value->type = type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_BOOLEAN);
		value->data.boolean = (g_ablExec->tos->integer ? true : false);
		}
	else if (paramTypePtr == CharTypePtr) {
		value->type = type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_CHAR);
		value->data.character  = g_ablExec->tos->byte;
		}
	else if (paramTypePtr == RealTypePtr) {
		value->type = type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_REAL);
		value->data.real = g_ablExec->tos->real;
		}
	else if (paramTypePtr->form == FRM_ARRAY) {
		if (paramTypePtr->info.array.elementTypePtr == CharTypePtr) {
			value->type = type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_CHAR_PTR);
			value->data.characterPtr = reinterpret_cast<char*>(g_ablExec->tos->address);
			}
		else if (paramTypePtr->info.array.elementTypePtr == IntegerTypePtr) {
			value->type = type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_INTEGER_PTR);
			value->data.integerPtr = reinterpret_cast<int*>(g_ablExec->tos->address);
			}
		else if (paramTypePtr->info.array.elementTypePtr == RealTypePtr) {
			value->type = type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_REAL_PTR);
			value->data.realPtr = reinterpret_cast<float*>(g_ablExec->tos->address);
			}
		else if (paramTypePtr->info.array.elementTypePtr == BooleanTypePtr) {
			value->type = type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_BOOLEAN_PTR);
			value->data.booleanPtr = reinterpret_cast<bool*>(g_ablExec->tos->address);
		}
	}
	if (type == -1)
		runtimeError(ABL_ERR_RUNTIME_INVALID_FUNCTION_ARGUMENT);
	pop();
	return(type);
}

//---------------------------------------------------------------------------

void ABLi_pushBoolean (bool value) {

	StackItemPtr valuePtr = ++g_ablExec->tos;

	if (valuePtr >= g_ablExec->stackLimit)
		runtimeError(ABL_ERR_RUNTIME_STACK_OVERFLOW);
	valuePtr->integer = value ? 1 : 0;
}

//---------------------------------------------------------------------------

void ABLi_pushInteger (int32_t value) {

	StackItemPtr valuePtr = ++g_ablExec->tos;

	if (valuePtr >= g_ablExec->stackLimit)
		runtimeError(ABL_ERR_RUNTIME_STACK_OVERFLOW);
	valuePtr->integer = value;
}

//---------------------------------------------------------------------------

void ABLi_pushReal (float value) {

	StackItemPtr valuePtr = ++g_ablExec->tos;

	if (valuePtr >= g_ablExec->stackLimit)
		runtimeError(ABL_ERR_RUNTIME_STACK_OVERFLOW);
	valuePtr->real = value;
}

//---------------------------------------------------------------------------

void ABLi_pushChar (char value) {

	StackItemPtr valuePtr = ++g_ablExec->tos;

	if (valuePtr >= g_ablExec->stackLimit)
		runtimeError(ABL_ERR_RUNTIME_STACK_OVERFLOW);
	valuePtr->integer = value;
}

//---------------------------------------------------------------------------

int32_t ABLi_peekInteger (void) {

	readArgToken();
	execExpression();
	return(g_ablExec->tos->integer);
}

//---------------------------------------------------------------------------

float ABLi_peekReal (void) {

	readArgToken();
	execExpression();
	return(g_ablExec->tos->real);
}

//---------------------------------------------------------------------------

bool ABLi_peekBoolean (void) {

	readArgToken();
	execExpression();
	return(g_ablExec->tos->integer == 1);
}

//---------------------------------------------------------------------------

char* ABLi_peekCharPtr (void) {

	readArgToken();
	execExpression();
	return(reinterpret_cast<char*>(g_ablExec->tos->address));
}

//---------------------------------------------------------------------------

int32_t* ABLi_peekIntegerPtr (void) {

	readArgToken();
	SymTableNodePtr idPtr = getCodeSymTableNodePtr();
	execVariable(idPtr, USE_REFPARAM);
	return((&(reinterpret_cast<StackItemPtr>(g_ablExec->tos->address))->integer));
}

//---------------------------------------------------------------------------

float* ABLi_peekRealPtr (void) {

	readArgToken();
	SymTableNodePtr idPtr = getCodeSymTableNodePtr();
	execVariable(idPtr, USE_REFPARAM);
	return((&(reinterpret_cast<StackItemPtr>(g_ablExec->tos->address))->real));
}

//---------------------------------------------------------------------------

void ABLi_pokeInteger (int32_t val) {

	g_ablExec->tos->integer = val;
}

//---------------------------------------------------------------------------

void ABLi_pokeReal (float val) {

	g_ablExec->tos->real = val;
}

//---------------------------------------------------------------------------

void ABLi_pokeBoolean (bool val) {

	g_ablExec->tos->integer = val ? 1 : 0;
}
