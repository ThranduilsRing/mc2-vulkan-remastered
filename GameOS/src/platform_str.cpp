#include "platform_str.h"

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>

int S_strcmp(const char* left, const char* right)
{
    return std::strcmp(left, right);
}

int S_strncmp(const char* left, const char* right, size_t count)
{
    return std::strncmp(left, right, count);
}

int S_stricmp(const char* left, const char* right)
{
    return _stricmp(left, right);
}

int S_strnicmp(const char* left, const char* right, size_t count)
{
    return _strnicmp(left, right, count);
}

char* S_strupr(char* value)
{
    for (char* byte = value; *byte != '\0'; ++byte)
        *byte = static_cast<char>(std::toupper(static_cast<unsigned char>(*byte)));
    return value;
}

char* S_strlwr(char* value)
{
    for (char* byte = value; *byte != '\0'; ++byte)
        *byte = static_cast<char>(std::tolower(static_cast<unsigned char>(*byte)));
    return value;
}

int S_vsnprintf(char* buffer, size_t capacity, const char* format, va_list arguments)
{
    return std::vsnprintf(buffer, capacity, format, arguments);
}

int S_snprintf(char* buffer, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int length = S_vsnprintf(buffer, capacity, format, arguments);
    va_end(arguments);
    return length;
}
