// Platform R1 public header: the file / registry / user-data / shared-library seam (design: .claude/cleanup/platform-module-design.md).
// Fixed-width types only: no DWORD, HSTRRES or gos_* types cross this header.
//
// R1 moved (implementation lives in Platform/FileSystem.cpp, gos_* wrappers forward here):
//   shared library primitives under gos_OpenResourceDLL / gos_CloseResourceDLL
//   registry:  gos_LoadDataFromRegistry, gos_SaveDataToRegistry (stubs: no value is ever stored)
//   user data: gos_GetUserDataDirectory
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace mc2::platform {

// Match loose physical files in the same order and with the same case rules as the legacy listing.
std::vector<std::string> GlobLooseFiles(const char* directory, const char* pattern);

enum class PathType { Other, File, Directory };
struct PathInfo {
    PathType type;
    std::int64_t modified;
    std::uint64_t size;
};
bool QueryPath(const char* path, PathInfo* info = nullptr);

// The direct children of directory (no "." or ".."), in GlobLooseFiles(directory, "*") order, each carrying the
// type, size and last-write time QueryPath reports (files straight from the listing). Recursive walks use this instead of
// GlobLooseFiles + QueryPath per entry: one directory read per directory rather than one path query per file
// (a per-file query made the 19K-file compat-core walk ~40x slower and stalled the main thread on a mod switch).
struct DirectoryEntry {
    std::string name;
    PathInfo info;
};
std::vector<DirectoryEntry> ListDirectory(const char* directory);
bool IsLooseFile(const char* path);
bool RemovePath(const char* path);
void CreateSaveDirectory(const char* path);
void CopyLooseFile(const char* from, const char* to);
void ResetFileAttributes(const char* path);
const char* ExecutableDirectory();

// Read up to capacity bytes from a loose file. False when opening fails.
bool ReadLooseFile(const char* path, void* buffer, std::size_t capacity, std::size_t& size);

// Set by the Linux game before startup. Tools keep their working-directory paths.
inline std::filesystem::path runtimeCacheRoot;
inline std::filesystem::path runtimeStateRoot;

// Load a shared library (dlopen / SDL_LoadObject); nullptr on failure.
void* OpenSharedLibrary(const char* fileName);
void CloseSharedLibrary(void* handle);
// Address of an exported symbol, nullptr when absent.
void* LoadSharedFunction(void* handle, const char* name);
// Pending loader error text (dlerror semantics: reading it clears it), nullptr when none.
const char* SharedLibraryError();

// gos_LoadDataFromRegistry: no value is ever stored, so *size is always set to 0 and data is left untouched.
void LoadDataFromRegistry(const char* keyName, void* data, std::uint32_t* size, bool localMachine);
// gos_SaveDataToRegistry: a no-op; nothing is stored.
void SaveDataToRegistry(const char* keyName, void* data, std::uint32_t size);
// gos_GetUserDataDirectory: per-user config directory (created when missing) into userDir; false on failure.
bool GetUserDataDirectory(std::span<char> userDir);
// Player-readable reason (naming the folder) for the last GetUserDataDirectory failure; empty when it did not fail.
const char* UserDataDirectoryFailure();

} // namespace mc2::platform
