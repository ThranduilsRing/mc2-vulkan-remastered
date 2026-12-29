#pragma once

#include "platform_winerror.h"
#include <string.h>
#include "platform_basetsd.h"

#ifndef __int64
#define __int64 long long
#endif

#define VOID void

using CHAR = char;
using TCHAR = char;
using SHORT = short;
using LONG = int32_t;
using ULONG = uint32_t;
using PULONG = ULONG*;

using PVOID = void*;
using LPVOID = void*;
using HANDLE = void*;

using LPSTR = char*;
using LPCH = char*;
using PCH = char*;
using LPTSTR = char*;
using LPCSTR = const char*;
using LPCTSTR = const char*;

using WCHAR = wchar_t;
using LPWSTR = WCHAR*;
using PWSTR = WCHAR*;
using LPCWSTR = const WCHAR*;

using LONGLONG = long long;
using ULONGLONG = unsigned long long;

constexpr DWORD FILE_ATTRIBUTE_READONLY = 0x1;
constexpr DWORD FILE_ATTRIBUTE_DIRECTORY = 0x10;
constexpr DWORD FILE_ATTRIBUTE_NORMAL = 0x80;

typedef struct _SECURITY_ATTRIBUTES {
    DWORD nLength;
    LPVOID lpSecurityDescriptor;
    BOOL bInheritHandle;
} SECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;
