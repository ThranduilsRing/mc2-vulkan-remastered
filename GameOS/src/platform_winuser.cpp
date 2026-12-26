#ifndef PLATFORM_WINDOWS

#include "platform_windows.h"

#include <cctype>
#include <cwctype>

int GetSystemMetrics(int)
{
    return 0;
}

SHORT GetAsyncKeyState(int)
{
    return 0;
}

LPSTR CharLowerA(LPSTR text)
{
    for (char* cursor = text; *cursor != '\0'; ++cursor)
        *cursor = static_cast<char>(std::tolower(static_cast<unsigned char>(*cursor)));
    return text;
}

LPSTR CharUpperA(LPSTR text)
{
    for (char* cursor = text; *cursor != '\0'; ++cursor)
        *cursor = static_cast<char>(std::toupper(static_cast<unsigned char>(*cursor)));
    return text;
}

LPWSTR CharLowerW(LPWSTR text)
{
    for (wchar_t* cursor = text; *cursor != L'\0'; ++cursor)
        *cursor = static_cast<wchar_t>(std::towlower(*cursor));
    return text;
}

LPWSTR CharUpperW(LPWSTR text)
{
    for (wchar_t* cursor = text; *cursor != L'\0'; ++cursor)
        *cursor = static_cast<wchar_t>(std::towupper(*cursor));
    return text;
}

#endif
