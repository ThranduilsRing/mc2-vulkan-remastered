#if !defined(PLATFORM_WINDOWS)
#include "platform_windows.h"

#include "mc2fmt.h"

#include <cctype>
#include <cstdio>
#include <cwchar>
#include <cwctype>

int GetSystemMetrics(int)
{
    return 0;
}

SHORT GetAsyncKeyState(int)
{
    return 0;
}

int MessageBoxA(HWND, LPCSTR title, LPCSTR message, UINT)
{
    mc2::fmt::print_out("MSGBOX: {} : {}\n", mc2::fmt::safe(title), mc2::fmt::safe(message));
    return 0;
}

int MessageBoxW(HWND, LPCWSTR title, LPCWSTR message, UINT)
{
    std::wprintf(L"MSGBOX: %ls : %ls\n", title ? title : L"", message ? message : L"");
    return 0;
}

LPSTR CharLowerA(LPSTR text)
{
    for (char* ch = text; *ch != '\0'; ++ch)
        *ch = static_cast<char>(std::tolower(static_cast<unsigned char>(*ch)));
    return text;
}

LPSTR CharUpperA(LPSTR text)
{
    for (char* ch = text; *ch != '\0'; ++ch)
        *ch = static_cast<char>(std::toupper(static_cast<unsigned char>(*ch)));
    return text;
}

LPWSTR CharLowerW(LPWSTR text)
{
    for (wchar_t* ch = text; *ch != L'\0'; ++ch)
        *ch = static_cast<wchar_t>(std::towlower(*ch));
    return text;
}

LPWSTR CharUpperW(LPWSTR text)
{
    for (wchar_t* ch = text; *ch != L'\0'; ++ch)
        *ch = static_cast<wchar_t>(std::towupper(*ch));
    return text;
}
#endif
