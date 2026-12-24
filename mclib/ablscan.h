//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
//***************************************************************************
//
//								SCANNER.H
//
//***************************************************************************

#ifndef ABLSCAN_H
#define	ABLSCAN_H

#ifndef ABLGEN_H
#include"ablgen.h"
#endif

#ifndef ABLERR_H
#include"ablerr.h"
#endif

#include "mc2_czstring.h"
#include <cstddef>
#include<memory>
#include<string>
#include <stdint.h>
//***************************************************************************

inline constexpr int TAB_SIZE = 4;

//#define	MIN_INTEGER				-2147483648
inline constexpr int MAX_INTEGER = 2147483647;
inline constexpr int MAX_DIGIT_COUNT = 20;
inline constexpr int MAX_EXPONENT = 20;

//***************************************************************************

//------------
// TOKEN CODES

enum class TokenCodeType {
	TKN_NONE,
	TKN_IDENTIFIER,
	TKN_NUMBER,
	TKN_TYPE,
	TKN_STRING,
	TKN_STAR,
	TKN_LPAREN,
	TKN_RPAREN,
	TKN_MINUS,
	TKN_PLUS,
	TKN_EQUAL,
	TKN_LBRACKET,
	TKN_RBRACKET,
	TKN_COLON,
	TKN_SEMICOLON,
	TKN_LT,
	TKN_GT,
	TKN_COMMA,
	TKN_PERIOD,
	TKN_FSLASH,
	TKN_EQUALEQUAL,
	TKN_LE,
	TKN_GE,
	TKN_NE,
	TKN_EOF,
	TKN_ERROR,
	TKN_CODE,
	TKN_ORDER,
	TKN_STATE,
	TKN_AND,
	TKN_SWITCH,
	TKN_CASE,
	TKN_CONST,
	TKN_DIV,
	TKN_DO,
	TKN_OF,
	TKN_ELSE,
	TKN_END_IF,
	TKN_END_WHILE,
	TKN_END_FOR,
	TKN_END_FUNCTION,
	TKN_END_ORDER,
	TKN_END_STATE,
	TKN_END_MODULE,
	TKN_END_FSM,
	TKN_END_LIBRARY,
	TKN_END_VAR,
	TKN_END_CODE,
	TKN_END_CASE,
	TKN_END_SWITCH,
	TKN_FOR,
	TKN_FUNCTION,
	TKN_IF,
	TKN_MOD,
	TKN_NOT,
	TKN_OR,
	TKN_REPEAT,
	TKN_THEN,
	TKN_TO,
	TKN_UNTIL,
	TKN_VAR,
	TKN_REF,
	TKN_WHILE,
	TKN_ELSIF,
	TKN_RETURN,
	TKN_MODULE,
	TKN_FSM,
	TKN_TRANS,
	TKN_TRANS_BACK,
	TKN_LIBRARY,
	TKN_ETERNAL,
	TKN_STATIC,
	TKN_POUND,
	TKN_UNEXPECTED_TOKEN,
	TKN_STATEMENT_MARKER,
	TKN_ADDRESS_MARKER,
	NUM_TOKENS
};
using enum TokenCodeType;

enum class CharCodeType {
	CHR_LETTER,
	CHR_DIGIT,
	CHR_DQUOTE,
	CHR_SPECIAL,
	CHR_EOF
};
using enum CharCodeType;

struct ReservedWord {
	const char*			string;
	TokenCodeType	tokenCode;
};

//***************************************************************************

//------------------
// LITERAL structure

enum class LiteralType {
	LIT_INTEGER,
	LIT_REAL,
	LIT_STRING
};
using enum LiteralType;

struct Literal {
	LiteralType		type;
	struct {
		int32_t		integer;
		float		real;
		char		string[MAXLEN_TOKENSTRING];
	} value;
};

//---------------------------------------------------------------------------

struct CaseItem {
	int					labelValue;
	char*				branchLocation;
	struct CaseItem*	next;
};

using CaseItemPtr = CaseItem*;

//***************************************************************************

class ABLFile {

    public:

		std::string fileName;
		void*		file;

		static long (*createCB) (void** file, mc2::czstring fName);
		static long (*openCB) (void** file, mc2::czstring fName);
		static long (*closeCB) (void** file);
		static bool (*eofCB) (void* file);
		static long (*remainingCB) (void* file);
		static long (*readCB) (void* file, unsigned char* buffer, long length);
		using IntegerReader = int32_t (*)(void*);
		static IntegerReader readIntCB;
		static long (*readLongCB) (void* file);
		static long (*readStringCB) (void* file, unsigned char* buffer);
		static long (*readLineExCB) (void* file, unsigned char* buffer, long maxLength);
		static long (*writeCB) (void* file, unsigned char* buffer, long length);
		static long (*writeByteCB) (void* file, unsigned char byte);
		using IntegerWriter = long (*)(void*, int32_t);
		static IntegerWriter writeIntCB;
		static long (*writeLongCB) (void* file, long value);
		static long (*writeStringCB) (void* file, mc2::czstring buffer);

	public:



		void init (void);
	
		ABLFile (void) {
			init();
		}

		void destroy (void) noexcept;

		~ABLFile (void) noexcept {
			destroy();
		}
		
		ABLFile(const ABLFile&) = delete;
		ABLFile& operator=(const ABLFile&) = delete;

		// Adopts the opaque callback handle; close releases it before the name.
		void set (void* handle) {
			close();
			file = handle;
		}

		void* get (void) {
			return(file);
		}

		long create (mc2::czstring fileName);

		long open (mc2::czstring fileName);

		long close (void);

		bool eof (void);

		// Bytes left to read, or -1 when the file or the host's remaining callback is absent.
		long remaining (void) {
			return (file && remainingCB) ? remainingCB(file) : -1;
		}

		long read (unsigned char* buffer, long length);

		// -1 when fewer than four bytes are left.
		auto readInt() -> int32_t;
		long readLong (void);

		long readString (unsigned char* buffer, long capacity);

		long readLineEx (unsigned char* buffer, long maxLength);

		long write (unsigned char* buffer, long length);

		long writeByte (unsigned char val);

		// The host's result; 0 without a file.
		auto writeInt(int32_t value) -> long;
		long writeLong (long val);

		long writeString (mc2::czstring buffer);
};

//***************************************************************************

// The preprocessing call owns every include; the scanner globals only borrow them.
class ABLSourceFiles {
public:
	std::unique_ptr<ABLFile> files[MAX_INCLUDE_DEPTH];
	ABLSourceFiles();
	~ABLSourceFiles() noexcept;
	ABLSourceFiles(const ABLSourceFiles&) = delete;
	ABLSourceFiles& operator=(const ABLSourceFiles&) = delete;
};

//----------
// FUNCTIONS

inline CharCodeType calcCharCode (long ch);
long isReservedWord (void);

void skipComment (void);
void skipBlanks (void);
void getChar(void);
void crunchToken (void);
void downShiftWord (void);
void getToken(void);
void getWord (void);
void accumulateValue (float* valuePtr, SyntaxErrorType errCode);
void getNumber (void);
void getString (void);
void getSpecial (void);
bool tokenIn (TokenCodeType* tokenList);
void synchronize (TokenCodeType* tokenList1,
				  TokenCodeType* tokenList2,
				  TokenCodeType* tokenList3);
bool getSourceLine (void);
void printLine(char* line);
void initPageHeader(char* fileName);
void printPageHeader();

//----------
// VARIABLES

extern char			wordString[MAXLEN_TOKENSTRING];
extern int32_t		level;			// scope being compiled: 0 global, 1 the module, 2 a function
extern int32_t		lineNumber;		// current line of the current source file; the first is 1
extern int32_t		FileNumber;		// index of that file in SourceFiles; negative: none
// The ABL environment owns its memory: one pool resource per kind, alive from ABLi_init to the end of ABLi_close, which hands back
// every block still live (compiled symbols, types and code are never freed one by one). Blocks come back zero-filled: the eternal
// and static blocks are written verbatim into every save, so their bytes must be a function of the game state alone. Module
// instances, files and the debugger objects of other kinds use the C++ allocator (they are owned one by one).
enum class ABLPool : int { Symbol = 0, Code = 1, Stack = 2 };
void* ABL_alloc (ABLPool pool, size_t bytes);
void ABL_free (ABLPool pool, void* block);
// Live blocks across all pools, and whether a block is one of them (tests and the compile rollback use these).
size_t ABL_liveBlocks (void);
bool ABL_ownsBlock (const void* block);
extern void (*ABLDebugPrintCallback) (mc2::czstring s);
extern long (*ABLRandomCallback) (long range);
extern void (*ABLSeedRandomCallback) (unsigned long range);
extern unsigned long (*ABLGetTimeCallback) (void);
extern void (*ABLFatalCallback) (long code, mc2::czstring s);

//***************************************************************************
	
#endif


