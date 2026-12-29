#pragma once

#include <stdint.h>

#ifndef __int64
#define __int64 long long
#endif

using INT32 = int;
using UINT16 = unsigned short;
using INT_PTR = intptr_t;
using LONG_PTR = intptr_t;
using UINT_PTR = uintptr_t;
using ULONG_PTR = uintptr_t;

using PINT_PTR = INT_PTR*;
using PLONG_PTR = LONG_PTR*;
using PUINT_PTR = UINT_PTR*;
using PULONG_PTR = ULONG_PTR*;

using SIZE_T = ULONG_PTR;
using DWORD_PTR = ULONG_PTR;
using DWORD64 = unsigned long long;
