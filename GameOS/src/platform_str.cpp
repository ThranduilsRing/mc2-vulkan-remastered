#include "platform_str.h"

#include <cctype>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>

int S_strncmp(const char* lhs, const char* rhs, std::size_t count)
{
    return std::strncmp(lhs, rhs, count);
}

int S_stricmp(const char* lhs, const char* rhs)
{
    return _stricmp(lhs, rhs);
}

int S_strnicmp(const char* lhs, const char* rhs, std::size_t count)
{
    return _strnicmp(lhs, rhs, count);
}

char* S_strlwr(char* text)
{
    for (char* cursor = text; *cursor != '\0'; ++cursor)
        *cursor = static_cast<char>(std::tolower(static_cast<unsigned char>(*cursor)));
    return text;
}

char* S_strupr(char* text)
{
    for (char* cursor = text; *cursor != '\0'; ++cursor)
        *cursor = static_cast<char>(std::toupper(static_cast<unsigned char>(*cursor)));
    return text;
}

int S_snprintf(char* buffer, std::size_t count, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    const int result = std::vsnprintf(buffer, count, format, args);
    va_end(args);
    return result;
}
