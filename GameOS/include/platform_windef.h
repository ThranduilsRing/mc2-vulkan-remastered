#pragma once

#include <stdint.h>

using DWORD = unsigned int;
using UINT = unsigned int;
using BYTE = unsigned char;
using WORD = unsigned short;
using INT = int;
using FLOAT = float;
using DOUBLE = double;
using BOOL = int;

#include "platform_winnt.h"

using PBYTE = BYTE*;
using LPBYTE = BYTE*;
using LPLONG = LONG*;
using LPDWORD = DWORD*;
using LPCVOID = const void*;

using WPARAM = UINT_PTR;
using LPARAM = LONG_PTR;
using LRESULT = LONG_PTR;
#ifndef _HRESULT_DEFINED
#define _HRESULT_DEFINED
using HRESULT = LONG;
#endif
using ATOM = WORD;
using HGDIOBJ = void*;

using HACCEL = HANDLE;
using HBITMAP = HANDLE;
using HBRUSH = HANDLE;
using HDC = HANDLE;
using HFONT = HANDLE;
using HICON = HANDLE;
using HKEY = HANDLE;
using HINSTANCE = HANDLE;
using HWND = HANDLE;
using HCURSOR = HICON;
using HMODULE = HINSTANCE;

using COLORREF = DWORD;

struct tagRECT {
    LONG left;
    LONG top;
    LONG right;
    LONG bottom;
};
using RECT = tagRECT;
using LPRECT = tagRECT*;
using PRECT = tagRECT*;

struct tagPOINT {
    LONG x;
    LONG y;
};
using POINT = tagPOINT;
using LPPOINT = tagPOINT*;
using POINTL = POINT;

struct tagSIZE {
    LONG cx;
    LONG cy;
};
using SIZE = tagSIZE;
using LPSIZE = tagSIZE*;

struct tagPOINTS {
    SHORT x;
    SHORT y;
};
using POINTS = tagPOINTS;

#ifdef MAX_PATH
#undef MAX_PATH
#endif
#define MAX_PATH 260

#ifndef NULL
#define NULL 0
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef TRUE
#define TRUE 1
#endif

#ifndef WINAPI
#define WINAPI
#endif
#ifndef APIENTRY
#define APIENTRY
#endif
#ifndef CALLBACK
#define CALLBACK
#endif

#define MAKEWORD(low, high) \
    static_cast<WORD>((static_cast<DWORD_PTR>(low) & 0xffu) | ((static_cast<DWORD_PTR>(high) & 0xffu) << 8))
#define LOWORD(value) static_cast<WORD>(static_cast<DWORD_PTR>(value) & 0xffffu)
#define HIWORD(value) static_cast<WORD>((static_cast<DWORD_PTR>(value) >> 16) & 0xffffu)
