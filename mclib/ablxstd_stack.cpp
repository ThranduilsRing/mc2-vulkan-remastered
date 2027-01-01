// ABL standard routines: the ABLi_pop / push / peek / poke accessors for the interpreter stack.
// Declared in the class headers; shared names in ablxstd_internal.h.
#include "ablxstd_internal.h"
#include "abl_string_append.h"
#include <algorithm>
#include <iterator>
#include <span>
#include "ablerr.h"



//***************************************************************************
// USEFUL ABL HELP ROUTINES
//***************************************************************************

// Every accessor below takes one argument out of the code stream; execStandardRoutineCall compares this count with the declared list.
int g_ablArgReads = 0;

// A direct call (abl::callBuiltin, at the end of this file) has no code stream. While one runs, every accessor below serves the caller's
// prepared arguments instead, in order. An argument the body reads beyond its declared list is zero (its arrays: a spare zero block).
namespace {
struct DirectFrame {
	std::span<abl::DirectArg> args;
	size_t next = 0;
	bool overRead = false;
	const AblExecContext* owner = nullptr;	// the context the direct call runs on: a script run from inside the call reads its own bytecode
	abl::DirectArg* take () {
		++g_ablArgReads;
		if (next < args.size()) return &args[next++];
		overRead = true;
		return nullptr;
	}
};
DirectFrame* s_direct = nullptr;
inline bool directHere () { return s_direct && s_direct->owner == g_ablExec; }
int s_spareIntegers[64];
float s_spareReals[64];
char s_spareChars[64];

int32_t directInteger () {
	const abl::DirectArg* a = s_direct->take();
	return (a && a->kind != abl::DirectArg::Real) ? a->integer : 0;
}
float directReal () {
	const abl::DirectArg* a = s_direct->take();
	if (!a) return 0.0f;
	return a->kind == abl::DirectArg::Real ? a->real : static_cast<float>(a->integer);
}
std::span<int> directIntegers () {
	const abl::DirectArg* a = s_direct->take();
	return (a && a->kind == abl::DirectArg::Integers && !a->integers.empty()) ? a->integers : std::span<int>(s_spareIntegers);
}
std::span<float> directReals () {
	const abl::DirectArg* a = s_direct->take();
	return (a && a->kind == abl::DirectArg::Reals && !a->reals.empty()) ? a->reals : std::span<float>(s_spareReals);
}
std::span<char> directChars () {
	const abl::DirectArg* a = s_direct->take();
	return (a && a->kind == abl::DirectArg::Chars && !a->chars.empty()) ? a->chars : std::span<char>(s_spareChars);
}
// peek leaves the argument's slot on the stack so that a poke can turn it into the result.
template <class T> T* directPeekAddress (T* address) {
	ABLi_pushInteger(0);
	g_ablExec->tos->address = reinterpret_cast<Address>(address);
	return address;
}
}

static void readArgToken (void) {

	++g_ablArgReads;
	getCodeToken();
}

char ABLi_popChar (void) {

	if (directHere()) return static_cast<char>(directInteger());
	readArgToken();
	execExpression();
	char val = static_cast<char>(g_ablExec->tos->integer);
	pop();
	
	return(val);
}

//---------------------------------------------------------------------------

int32_t ABLi_popInteger (void) {

	if (directHere()) return directInteger();
	readArgToken();
	execExpression();
	int val = g_ablExec->tos->integer;
	pop();
	
	return(val);
}

//---------------------------------------------------------------------------

float ABLi_popReal (void) {

	if (directHere()) return directReal();
	readArgToken();
	execExpression();
	float val = g_ablExec->tos->real;
	pop();

	return(val);
}

//---------------------------------------------------------------------------

float ABLi_popIntegerReal (void) {

	if (directHere()) return directReal();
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

	if (directHere()) return directInteger() == 1;
	readArgToken();
	execExpression();
	int val = g_ablExec->tos->integer;
	pop();
	
	return(val == 1);
}

//---------------------------------------------------------------------------

char* ABLi_popCharPtr (void) {

	if (directHere()) return directChars().data();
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

	if (directHere()) return directChars();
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

	if (directHere()) return directIntegers().data();
	readArgToken();
	SymTableNodePtr idPtr = getCodeSymTableNodePtr();
	execVariable(idPtr, USE_REFPARAM);
	int* integerPtr = (&(reinterpret_cast<StackItemPtr>(g_ablExec->tos->address))->integer);
	pop();

	return(integerPtr);
}

std::span<int> ABLi_popIntBuf(void) {

	if (directHere()) return directIntegers();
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

	if (directHere()) return directReals();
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

	if (directHere()) return directReals().data();
	readArgToken();
	SymTableNodePtr idPtr = getCodeSymTableNodePtr();
	execVariable(idPtr, USE_REFPARAM);
	float* realPtr = (&(reinterpret_cast<StackItemPtr>(g_ablExec->tos->address))->real);
	pop();

	return(realPtr);
}

//---------------------------------------------------------------------------

char* ABLi_popBooleanPtr (void) {

	if (directHere()) return directChars().data();
	//--------------------------
	// Get destination string...
	readArgToken();
	execExpression();
	char* charPtr = reinterpret_cast<char*>(g_ablExec->tos->address);
	pop();

	return(charPtr);
}

//---------------------------------------------------------------------------

static long directAnything (ABLStackItem* value) {
	const abl::DirectArg* a = s_direct->take();
	value->type = -1;
	if (!a) return -1;
	switch (a->kind) {
		case abl::DirectArg::Integer:  value->type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_INTEGER); value->data.integer = a->integer; break;
		case abl::DirectArg::Boolean:  value->type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_BOOLEAN); value->data.boolean = a->integer != 0; break;
		case abl::DirectArg::Real:     value->type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_REAL); value->data.real = a->real; break;
		case abl::DirectArg::Chars:    value->type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_CHAR_PTR); value->data.characterPtr = a->chars.data(); break;
		case abl::DirectArg::Integers: value->type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_INTEGER_PTR); value->data.integerPtr = a->integers.data(); break;
		case abl::DirectArg::Reals:    value->type = std::to_underlying(ABLStackItemType::ABL_STACKITEM_REAL_PTR); value->data.realPtr = a->reals.data(); break;
	}
	return value->type;
}

//---------------------------------------------------------------------------

long ABLi_popAnything (ABLStackItem* value) {

	if (directHere()) return directAnything(value);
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

	if (directHere()) { const int32_t v = directInteger(); ABLi_pushInteger(v); return v; }
	readArgToken();
	execExpression();
	return(g_ablExec->tos->integer);
}

//---------------------------------------------------------------------------

float ABLi_peekReal (void) {

	if (directHere()) { const float v = directReal(); ABLi_pushReal(v); return v; }
	readArgToken();
	execExpression();
	return(g_ablExec->tos->real);
}

//---------------------------------------------------------------------------

bool ABLi_peekBoolean (void) {

	if (directHere()) { const bool v = directInteger() == 1; ABLi_pushBoolean(v); return v; }
	readArgToken();
	execExpression();
	return(g_ablExec->tos->integer == 1);
}

//---------------------------------------------------------------------------

char* ABLi_peekCharPtr (void) {

	if (directHere()) return directPeekAddress(directChars().data());
	readArgToken();
	execExpression();
	return(reinterpret_cast<char*>(g_ablExec->tos->address));
}

//---------------------------------------------------------------------------

int32_t* ABLi_peekIntegerPtr (void) {

	if (directHere()) return directPeekAddress(directIntegers().data());
	readArgToken();
	SymTableNodePtr idPtr = getCodeSymTableNodePtr();
	execVariable(idPtr, USE_REFPARAM);
	return((&(reinterpret_cast<StackItemPtr>(g_ablExec->tos->address))->integer));
}

//---------------------------------------------------------------------------

float* ABLi_peekRealPtr (void) {

	if (directHere()) return directPeekAddress(directReals().data());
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

//***************************************************************************
// DIRECT HOST CALLS
//***************************************************************************

namespace abl {

static bool sameName (const char* a, const char* b) {
	for (;; ++a, ++b) {
		const char x = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a + 32) : *a;
		const char y = (*b >= 'A' && *b <= 'Z') ? static_cast<char>(*b + 32) : *b;
		if (x != y) return false;
		if (!x) return true;
	}
}

// The interpreter's own routines (return, print, abs, ...) sit below NUM_ABL_ROUTINES and read the code stream themselves: never direct.
static bool hostFunction (long key) {
	return key >= FirstHostFunctionKey && key < NumStandardFunctions && FunctionInfoTable[key].name[0] &&
		FunctionCallbackTable[key];
}

long builtinKey (mc2::czstring name) {
	if (!name || !*name) return -1;
	for (long key = 0; key < NumStandardFunctions; ++key)
		if (hostFunction(key) && sameName(FunctionInfoTable[key].name, name)) return key;
	return -1;
}

static char paramLetter (FunctionParamType type) {
	switch (type) {
		case PARAM_TYPE_ANYTHING:      return '?';
		case PARAM_TYPE_CHAR:          return 'c';
		case PARAM_TYPE_INTEGER:       return 'i';
		case PARAM_TYPE_REAL:          return 'r';
		case PARAM_TYPE_BOOLEAN:       return 'b';
		case PARAM_TYPE_INTEGER_REAL:  return '*';
		case PARAM_TYPE_CHAR_ARRAY:    return 'C';
		case PARAM_TYPE_INTEGER_ARRAY: return 'I';
		case PARAM_TYPE_REAL_ARRAY:    return 'R';
		case PARAM_TYPE_BOOLEAN_ARRAY: return 'B';
		case PARAM_TYPE_REAL_REF:      return 'v';
		default:                       return 0;
	}
}

bool builtinSignature (long key, char params[MAX_FUNCTION_PARAMS + 1], char& returns) {
	params[0] = 0;
	returns = 0;
	if (!hostFunction(key)) return false;
	const StandardFunctionInfo& info = FunctionInfoTable[key];
	const long count = info.numParams < MAX_FUNCTION_PARAMS ? info.numParams : MAX_FUNCTION_PARAMS;
	for (long i = 0; i < count; ++i) params[i] = paramLetter(info.params[i]);
	params[count] = 0;
	returns = info.returnType == RETURN_TYPE_INTEGER ? 'i' : info.returnType == RETURN_TYPE_REAL ? 'r' : info.returnType == RETURN_TYPE_BOOLEAN ? 'b' : 0;
	return true;
}

// An argument is accepted only as the kind its parameter letter declares; an array must have room (the caller sizes it per function).
static bool directArgFits (FunctionParamType type, const DirectArg& a) {
	// The argument's own representation first (a `?` parameter takes any kind, but never an empty array or a Boolean beyond 0 and 1).
	if (a.kind == DirectArg::Boolean && a.integer != 0 && a.integer != 1) return false;
	if (a.kind == DirectArg::Integers && a.integers.empty()) return false;
	if (a.kind == DirectArg::Reals && a.reals.empty()) return false;
	if (a.kind == DirectArg::Chars && a.chars.empty()) return false;
	switch (type) {
		case PARAM_TYPE_ANYTHING:      return true;
		case PARAM_TYPE_CHAR:
		case PARAM_TYPE_INTEGER:       return a.kind == DirectArg::Integer;
		case PARAM_TYPE_REAL:          return a.kind == DirectArg::Real;
		case PARAM_TYPE_BOOLEAN:       return a.kind == DirectArg::Boolean && (a.integer == 0 || a.integer == 1);
		case PARAM_TYPE_INTEGER_REAL:  return a.kind == DirectArg::Integer || a.kind == DirectArg::Real;
		case PARAM_TYPE_CHAR_ARRAY:
		case PARAM_TYPE_BOOLEAN_ARRAY: return a.kind == DirectArg::Chars && !a.chars.empty();
		case PARAM_TYPE_INTEGER_ARRAY: return a.kind == DirectArg::Integers && !a.integers.empty();
		case PARAM_TYPE_REAL_ARRAY:
		case PARAM_TYPE_REAL_REF:      return a.kind == DirectArg::Reals && !a.reals.empty();
		default:                       return false;
	}
}

mc2::czstring callBuiltin (long key, std::span<DirectArg> args, DirectResult& result) {
	result = {};
	if (!hostFunction(key)) return "unknown function";
	const StandardFunctionInfo& info = FunctionInfoTable[key];
	if (static_cast<long>(args.size()) != info.numParams) return "wrong number of arguments";
	for (long i = 0; i < info.numParams; ++i)
		if (!directArgFits(info.params[i], args[static_cast<size_t>(i)])) {
			result.badArgument = static_cast<int>(i) + 1;
			return "argument of the wrong kind";
		}

	AblExecContext context(16);   // its own small stack: a result slot and the peeked arguments
	context.resetStack();
	const StackItemPtr base = context.tos;
	DirectFrame frame{args};
	frame.owner = &context;
	std::fill(std::begin(s_spareIntegers), std::end(s_spareIntegers), 0);	// the zero blocks are zero again for every call
	std::fill(std::begin(s_spareReals), std::end(s_spareReals), 0.0f);
	std::fill(std::begin(s_spareChars), std::end(s_spareChars), '\0');
	bool failed = false;
	{
		AblExecScope scope(context);
		struct Restore {
			DirectFrame* direct; bool skipOrder; int reads;
			~Restore () { s_direct = direct; SkipOrder = skipOrder; g_ablArgReads = reads; }
		} restore{s_direct, SkipOrder, g_ablArgReads};
		s_direct = &frame;
		SkipOrder = false;
		try { (*FunctionCallbackTable[key])(); }
		catch (const ABLRuntimeFailure&) { failed = true; }
	}
	if (failed) return "the function reported a script fault";
	if (frame.overRead || frame.next != args.size()) return "the function read another number of arguments than it declares";
	const bool has = context.tos > base;   // a typed function that pushes nothing answers 0, as in a script
	switch (info.returnType) {
		case RETURN_TYPE_INTEGER: result.type = 'i'; result.integer = has ? context.tos->integer : 0; break;
		case RETURN_TYPE_REAL:    result.type = 'r'; result.real = has ? context.tos->real : 0.0f; break;
		case RETURN_TYPE_BOOLEAN: result.type = 'b'; result.integer = (has && context.tos->integer == 1) ? 1 : 0; break;
		default: break;
	}
	return nullptr;
}

}  // namespace abl
