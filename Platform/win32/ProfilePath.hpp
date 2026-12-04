#pragma once

#include <windows.h>
#include <span>

namespace mc2::platform {

inline bool ProfilePathToUtf8(const wchar_t* path, std::span<char> out)
{
    return !out.empty() && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        path, -1, out.data(), static_cast<int>(out.size()), nullptr, nullptr) > 0;
}

} // namespace mc2::platform
