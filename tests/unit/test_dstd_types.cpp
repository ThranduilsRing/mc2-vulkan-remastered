// Trigger path: mclib/dstd.h.
// Compile-time only: a PI defined earlier stays, and the four Windows types agree with the platform's own headers.
#undef PI
#define PI 3
#include "dstd.h"
static_assert(PI == 3, "dstd.h must not replace a PI that is already there");
#undef PI

#include "platform_windows.h"  // declares the same names again: another type for one of them would not compile

#include <type_traits>

#if defined(PLATFORM_WINDOWS)
static_assert(std::is_same_v<DWORD, unsigned long>);
#else
static_assert(std::is_same_v<DWORD, unsigned int>);
#endif
static_assert(sizeof(DWORD) == 4);
static_assert(std::is_same_v<UINT, unsigned int>);
static_assert(std::is_same_v<BYTE, unsigned char>);
static_assert(std::is_same_v<PVOID, void*>);
