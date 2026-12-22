#include "platform_str.h"
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
// Built on every platform, and into tools and tests that link nothing else of the shim.
int S_strncmp(const char* left, const char* right, size_t count) { return std::strncmp(left, right, count); }
int S_stricmp(const char* left, const char* right) { return _stricmp(left, right); }
int S_strnicmp(const char* left, const char* right, size_t count) { return _strnicmp(left, right, count); }
// Runs every byte of the text through a C library case function.
static char* convertCase(char* text, int (*convert)(int))
{
    for (char* at = text; *at != '\0'; ++at)
        *at = static_cast<char>(convert(static_cast<unsigned char>(*at)));
    return text;
}
char* S_strlwr(char* text) { return convertCase(text, std::tolower); }
char* S_strupr(char* text) { return convertCase(text, std::toupper); }
// Prints straight into the caller's buffer.
int S_snprintf(char* buffer, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int length = std::vsnprintf(buffer, capacity, format, arguments);
    va_end(arguments);
    return length;
}
