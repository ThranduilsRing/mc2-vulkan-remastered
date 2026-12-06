// Save/user-data directory construction. A player profile path can be long and full of multibyte characters, so the
// directory is built with an explicit capacity check (never a silent truncation) and created through the wide
// filesystem API (a narrow ANSI call turns UTF-8 into mojibake on Windows 10 before 1903, where the UTF-8
// activeCodePage manifest does nothing).
#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace mc2::platform {

// Capacity of the global savePath buffer: a full user-data directory (the platform's 1024-byte UTF-8 buffer) plus the "savegame" tail.
inline constexpr std::size_t kSavePathCapacity = 1280;

// out = <userDir>SEP"savegame"SEP, or <overrideDir>SEP when overrideDir is non-empty. False (out left empty) when it does not fit.
inline bool FormatSaveDirectory(std::span<char> out, std::string_view userDir, std::string_view overrideDir, char sep)
{
    if (out.empty()) return false;
    out[0] = '\0';
    const std::string_view base = overrideDir.empty() ? userDir : overrideDir;
    const std::string tail = overrideDir.empty() ? std::string(1, sep) + "savegame" + sep : std::string(1, sep);
    if (base.empty() || base.size() + tail.size() >= out.size()) return false;
    base.copy(out.data(), base.size());
    std::copy(tail.begin(), tail.end(), out.data() + base.size());
    out[base.size() + tail.size()] = '\0';
    return true;
}

// UTF-8 text to a native path through the wide API.
inline std::filesystem::path Utf8Path(std::string_view utf8)
{
    return std::filesystem::u8path(utf8.begin(), utf8.end());
}

// Create dir (and missing parents) when absent; true when it exists as a directory afterwards.
inline bool EnsureDirectoryUtf8(std::string_view utf8Dir, std::error_code& error)
{
    const auto path = Utf8Path(utf8Dir);
    error.clear();
    if (std::filesystem::is_directory(path, error)) return true;
    error.clear();
    std::filesystem::create_directories(path, error);
    return !error && std::filesystem::is_directory(path, error);
}

} // namespace mc2::platform
