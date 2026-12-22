#pragma once
// The Win32 names the engine still uses: from the SDK on Windows, from the shim headers everywhere else.
// NOMINMAX has to stand before those headers: without it they define min and max as macros, which breaks std::min and std::max.
#ifndef NOMINMAX
#define NOMINMAX  // empty, like every other definition of it in the tree
#endif
#if defined(PLATFORM_WINDOWS)
#include "../../Platform/win32/NativeSdk.hpp"
#else  // macOS and Linux
#include "platform_intrinsics.h"
#include "platform_str.h"
#include "platform_stdlib.h"
#include "platform_io.h"
// The basic types come first: the two headers after platform_windef.h use them and include nothing themselves.
#include "platform_windef.h"
#include "../src/platform_winbase.h"
#include "platform_winuser.h"
#endif
