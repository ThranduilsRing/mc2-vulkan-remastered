#pragma once
// The Win32 codes that the file calls of the shim (src/platform_winbase.cpp) report through GetLastError. Windows fixes the values.
constexpr auto ERROR_NO_MORE_FILES = 18L;
constexpr auto ERROR_ALREADY_EXISTS = 183L;
constexpr auto ERROR_PATH_NOT_FOUND = 3L;
