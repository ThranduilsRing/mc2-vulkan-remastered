#pragma once
#include <cstdint>

// Match the Win32 SDK on Windows and keep VFX fields 32 bits on LP64 hosts.
#ifdef _WIN32
using ULONG = unsigned long;
using LONG = signed long;
#else
using ULONG = std::uint32_t;
using LONG = std::int32_t;
#endif
