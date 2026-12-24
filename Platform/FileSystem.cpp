// Platform R1 (design: .claude/cleanup/platform-module-design.md): the shared-library primitives, registry stubs and
// user data directory behind gos_OpenResourceDLL/gos_CloseResourceDLL (the DL_* loader helpers), gos_LoadDataFromRegistry,
// gos_SaveDataToRegistry and gos_GetUserDataDirectory; the gos_* entry points forward here.
// The registry is an interface only: no value is ever stored, so every look-up reports size 0.
#include "FileSystem.hpp"
#include "Memory.hpp"
#include "SaveDir.hpp"

#include "gameos.hpp"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()
#include "mc2fmt.h"
#include "utils/mc2log.h"

#include <stdlib.h> // getenv
#include <string.h>
#include <SDL3/SDL_loadso.h>
#ifdef PLATFORM_WINDOWS
#include <Shlobj.h> // SHGetKnownFolderPath
#include <Objbase.h> // CoTaskMemFree
#include "win32/ProfilePath.hpp"
#else // Linux and macOS
#include <dlfcn.h>
#endif

namespace mc2::platform {
void CreateSaveDirectory(const char* path) { CreateDirectory(path, nullptr); }
void CopyLooseFile(const char* from, const char* to) { CopyFile(from, to, false); }
void ResetFileAttributes(const char* path) { SetFileAttributes(path, FILE_ATTRIBUTE_NORMAL); }

void ProbeStartupMemory()
{
#ifdef PLATFORM_WINDOWS
    constexpr std::size_t size = 123000000;
    if (void* allocation = VirtualAlloc(nullptr, size, MEM_COMMIT, PAGE_READWRITE))
        VirtualFree(allocation, size, MEM_RELEASE);
#endif
}

// Shared libraries: SDL's loader on Windows, the system's dynamic linker elsewhere.
#ifdef PLATFORM_WINDOWS
void* OpenSharedLibrary(const char* name) {
	return SDL_LoadObject(name);
}
void CloseSharedLibrary(void* handle) {
	SDL_UnloadObject(static_cast<SDL_SharedObject*>(handle));
}
void* LoadSharedFunction(void* handle, const char* name) {
	return reinterpret_cast<void*>(SDL_LoadFunction(static_cast<SDL_SharedObject*>(handle), name));
}
// dlerror semantics for SDL's per-thread error text: reported once, then forgotten. Callers print the text after SDL's
// state was cleared, so it is copied; the copy lasts until this thread asks again.
const char* SharedLibraryError() {
	thread_local std::string reported;
	reported.assign(SDL_GetError()); SDL_ClearError();
	return reported.empty() ? nullptr : reported.c_str(); }
#else // Linux and macOS
void* OpenSharedLibrary(const char* name) {
    return dlopen(name, RTLD_LAZY);
}
void CloseSharedLibrary(void* handle) {
	dlclose(handle);
}
void* LoadSharedFunction(void* handle, const char* name) {
	return dlsym(handle, name);
}
const char* SharedLibraryError() {
	 const char* err = dlerror();
	 return err;
}
#endif

// SaveDataToRegistry keeps nothing, so there is never a value to load: the size is 0 and the data stays as it was.
void LoadDataFromRegistry(const char*, void*, std::uint32_t* size, bool) { *size = 0; }
void SaveDataToRegistry(const char*, void*, std::uint32_t) {}

static std::string g_userDataFailure;
const char* UserDataDirectoryFailure() { return g_userDataFailure.c_str(); }

// MC2_USER_DIR (absolute path) replaces the whole per-user root: saves, caches, crash database and every other per-user file
// hang off it. WHAT: isolated profiles for release/install testing and portable installs. WHY: the Windows root comes from
// SHGetKnownFolderPath, which ignores a USERPROFILE override, so a test could otherwise only run against the real profile.
// An unset/empty value means the normal profile; a relative or uncreatable one falls back to it with one log line.
static bool UserDirOverride(std::span<char> user_dir)
{
    const std::string dir = mc2::gate::str<"MC2_USER_DIR">();
    if (dir.empty())
        return false;
    static bool warned = false;
    const auto reject = [&](const char* why) {
        if (!warned)
            MC2_LOG(Core, Debug, "MC2_USER_DIR={} ignored: {}; using the default user folder", mc2::fmt::safe(dir.c_str()), why);
        warned = true;
        return false;
    };
    if (!Utf8Path(dir).is_absolute())
        return reject("not an absolute path");
    std::error_code error;
    if (!EnsureDirectoryUtf8(dir, error))
        return reject("cannot be created");
    if (dir.size() >= user_dir.size())
        return reject("path too long");
    memcpy(user_dir.data(), dir.c_str(), dir.size() + 1);
    return true;
}

bool GetUserDataDirectory(std::span<char> user_dir)
{
    g_userDataFailure.clear();
    if (user_dir.empty())
        return false;
    if (UserDirOverride(user_dir))
        return true;
#ifndef PLATFORM_WINDOWS
    const char* data = getenv("XDG_DATA_HOME");
    const char* home = getenv("HOME");
    std::filesystem::path root = data ? data : "";
    if (!root.is_absolute() && home)
        root = std::filesystem::path(home) / ".local" / "share";
    if (!root.is_absolute())
        return false;
    const auto dir = root / "mechcommander2";
    const auto path = dir.string();
    if (path.size() >= user_dir.size())
        return false;
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (error)
        return false;
    memcpy(user_dir.data(), path.c_str(), path.size() + 1);
    return true;
#else
    char profile[1024] = {};
    PWSTR homeDir = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &homeDir);
    const bool converted = SUCCEEDED(result) && homeDir && ProfilePathToUtf8(homeDir, profile);
    CoTaskMemFree(homeDir);
    if (!converted) {
        g_userDataFailure = "Your Windows profile folder path could not be read or is too long for MechCommander 2 (limit 1023 bytes).";
        return false;
    }
    // Every installed copy keeps its saves, settings, caches and crash data under this name, and the launcher and scripts
    // build the same path: it must never change.
    const std::string dir = std::string(profile) + "/.mechcommander2";
    // Wide filesystem calls: a narrow _mkdir/stat turns UTF-8 into mojibake on Windows 10 before 1903.
    std::error_code error;
    if (!EnsureDirectoryUtf8(dir, error)) {
        MC2_LOG(Core, Debug, "user data directory {}: {}", mc2::fmt::safe(dir.c_str()), mc2::fmt::safe(error.message().c_str()));
        g_userDataFailure = "The folder for your saves and settings could not be created:\n\n" + dir + "\n\n" + error.message();
        return false;
    }
    if (dir.size() >= user_dir.size()) {
        g_userDataFailure = "The folder for your saves and settings has a path that is too long:\n\n" + dir;
        return false;
    }
    memcpy(user_dir.data(), dir.c_str(), dir.size() + 1); return true;
#endif
}

} // namespace mc2::platform
