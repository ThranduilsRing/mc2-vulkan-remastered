// Platform R1 public header: the file / registry / user-data / shared-library seam (design: .claude/cleanup/platform-module-design.md).
// Fixed-width types only: no DWORD, HSTRRES or gos_* types cross this header.
//
// R1 moved (implementation lives in Platform/FileSystem.cpp, gos_* wrappers forward here):
//   shared library primitives under gos_OpenResourceDLL / gos_CloseResourceDLL
//   registry:  gos_LoadDataFromRegistry, gos_SaveDataToRegistry
//   user data: gos_GetUserDataDirectory
#pragma once

#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace mc2::platform {

// Match loose physical files in the same order and with the same case rules as the legacy listing.
inline std::vector<std::string> GlobLooseFiles(const char* directory, const char* pattern) {
#ifdef _WIN32
    constexpr SDL_GlobFlags flags = SDL_GLOB_CASEINSENSITIVE;
#else
    constexpr SDL_GlobFlags flags = 0;
#endif
    int count = 0;
    std::unique_ptr<char*, decltype(&SDL_free)> names(SDL_GlobDirectory(directory, pattern, flags, &count), SDL_free);
    std::vector<std::string> files;
    for (int i = 0; i < count; ++i)
        files.emplace_back(names.get()[i]);
#ifndef _WIN32
    // The previous POSIX iterator used alphasort.
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        return std::strcoll(a.c_str(), b.c_str()) < 0;
    });
#endif
    return files;
}

// Load a shared library (dlopen / SDL_LoadObject); nullptr on failure.
void* OpenSharedLibrary(const char* fileName);
void CloseSharedLibrary(void* handle);
// Address of an exported symbol, nullptr when absent.
void* LoadSharedFunction(void* handle, const char* name);
// Pending loader error text (dlerror semantics: reading it clears it), nullptr when none.
const char* SharedLibraryError();

// gos_LoadDataFromRegistry: *size is set to the byte count written to data (0 when no stored value).
void LoadDataFromRegistry(const char* keyName, void* data, std::uint32_t* size, bool localMachine);
// gos_SaveDataToRegistry: not implemented upstream; kept as the same no-op.
void SaveDataToRegistry(const char* keyName, void* data, std::uint32_t size);
// gos_GetUserDataDirectory: per-user config directory (created when missing) into userDir; false on failure.
bool GetUserDataDirectory(std::span<char> userDir);

} // namespace mc2::platform
