#pragma once
// Stepping through text one character at a time, for the edit box and the fonts.
#ifdef PLATFORM_WINDOWS
// The CRT versions follow the active code page, in which a character may take two bytes.
#include <ctype.h>     // isleadbyte
#include <mbstring.h>  // _mbsinc, _mbsdec
#else  // macOS and Linux
// One byte is one character. The results are writable because callers cut the text there for a moment.
inline int isleadbyte(int) { return 0; }
inline unsigned char* _mbsinc(const unsigned char* at) { return const_cast<unsigned char*>(at + 1); }
// Null when there is no character before `at`.
inline unsigned char* _mbsdec(const unsigned char* text, const unsigned char* at)
{
    return at > text ? const_cast<unsigned char*>(at - 1) : nullptr;
}
#endif  // PLATFORM_WINDOWS
