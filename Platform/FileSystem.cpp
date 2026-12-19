// Platform R1 (design: .claude/cleanup/platform-module-design.md): the shared-library primitives, registry stubs and
// user data directory moved out of GameOS/gameos/gameos_res.cpp and gameos.cpp unchanged. The bodies below are the
// former gos_OpenResourceDLL/gos_CloseResourceDLL loader helpers (DL_*), gos_LoadDataFromRegistry,
// gos_SaveDataToRegistry and gos_GetUserDataDirectory; the gos_* entry points forward here. No behaviour change.
#include "FileSystem.hpp"
#include "Memory.hpp"
#include "SaveDir.hpp"

#include "gameos.hpp"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()
#include "mc2fmt.h"
#include "utils/mc2log.h"

#include <memory>
#include <stdlib.h> // getenv
#include <string.h>
#include <SDL3/SDL_loadso.h>

// fstat
#include <sys/types.h>
#include <sys/stat.h>
#ifndef PLATFORM_WINDOWS
#include <dlfcn.h>
#include <filesystem>
#include <unistd.h>
#else
#include <Shlobj.h> // SHGetKnownFolderPath
#include "win32/ProfilePath.hpp"
#include <Objbase.h> // CoTaskMemFree
#include <direct.h>
#define S_ISDIR(x) ((_S_IFDIR & (x))!=0)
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

namespace {

static const char* g_user_reg_file = ".registry";
static const char* g_user_base_config_dir = ".config";
static const char* g_user_config_dir = ".mechcommander2";

} // namespace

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
// mimic dlerror
const char* SharedLibraryError() {
	const char* err = SDL_GetError();
	SDL_ClearError();
	return strlen(err)==0 ? nullptr : err;
}
#else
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

// TODO: use inifile.h functionality for this
void LoadDataFromRegistry(const char* keyName, void* pData, std::uint32_t* szData, bool HKLM)
{
    // this code can be useful to get registry file location

    const char* home_dir = getenv("HOME");
    if(home_dir == nullptr)
    {
        MC2_LOG(Io, Debug, "gos_Registry: home directory is not set");
        *szData = 0;
        return;
    }

    const int cfg_dir_size = 1024;
    char cfg_dir[cfg_dir_size] = {0};

    const char* config_dir = getenv("XDG_CONFIG_HOME");
    if(config_dir == nullptr) {
        mc2::fmt::to_buf(cfg_dir, "{}/{}", mc2::fmt::safe(home_dir), mc2::fmt::safe(g_user_base_config_dir));
    } else {
        strncpy(cfg_dir, config_dir, 1023);
        cfg_dir[cfg_dir_size-1] = '\0';
    }

    struct stat st;
    if(-1 == stat(cfg_dir, &st)) {
        MC2_LOG(Core, Debug, "stat: {}", mc2::fmt::safe(strerror(errno)));
        *szData = 0;
        return;
    }
    if(!S_ISDIR(st.st_mode)) {
        MC2_LOG(Core, Debug, "gos_LoadDataFromRegistry: {} is not directory", mc2::fmt::safe(cfg_dir));
        *szData = 0;
        return;
    }

    // 1 + 1 =  for \0 and /
    const size_t confDirBytes = strlen(cfg_dir) + strlen(g_user_config_dir) + 1 + 1;
    auto mc2ConfDir = std::make_unique<char[]>(confDirBytes);
    char* mc2_conf_dir = mc2ConfDir.get();
    mc2::fmt::to_buf_n(mc2_conf_dir, confDirBytes, "{}/{}", cfg_dir, g_user_config_dir);

    // if directory does not exist create it
#ifndef PLATFORM_WINDOWS
    int permissions = S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH;
#endif
	if(-1 == stat(mc2_conf_dir, &st)) {
#ifdef PLATFORM_WINDOWS
        if(-1 == _mkdir(mc2_conf_dir)) {
#else
        if(-1 == mkdir(mc2_conf_dir, permissions)) {
#endif
            MC2_LOG(Core, Debug, "stat: {}", mc2::fmt::safe(strerror(errno)));
            *szData = 0;
            return;
        }
    }

    const size_t regFileBytes = strlen(mc2_conf_dir) + 1 + strlen(g_user_reg_file) + 1;
    auto regFile = std::make_unique<char[]>(regFileBytes);
    char* reg_file = regFile.get();
    mc2::fmt::to_buf_n(reg_file, regFileBytes, "{}/{}", mc2_conf_dir, g_user_reg_file);

    // check if reg file exists
    if(-1 == stat(reg_file, &st)) {
        *szData = 0;
        return;
    } else {
        *szData = 0;
        // open file and read value
    }
}

void SaveDataToRegistry(const char* keyName, void* pData, std::uint32_t szData)
{
    // TODO:
}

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
    const size_t len = user_dir.size();
	const int cfg_dir_size = 1024;
    char cfg_dir[cfg_dir_size] = {0};
#ifndef PLATFORM_WINDOWS
    struct stat st;
#endif

	PWSTR homeDir = nullptr;
	const HRESULT result = SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &homeDir);
	const bool converted = SUCCEEDED(result) && homeDir &&
		mc2::platform::ProfilePathToUtf8(homeDir, cfg_dir);
	CoTaskMemFree(homeDir);
	if (!converted) {
		g_userDataFailure = "Your Windows profile folder path could not be read or is too long for MechCommander 2 (limit 1023 bytes).";
		return false;
	}

    // 1 + 1 =  for \0 and /
    const size_t confDirBytes = strlen(cfg_dir) + strlen(g_user_config_dir) + 1 + 1;
    auto mc2_conf_dirOwner = std::make_unique_for_overwrite<char[]>(confDirBytes);
    char* mc2_conf_dir = mc2_conf_dirOwner.get();
    mc2::fmt::to_buf_n(mc2_conf_dir, confDirBytes, "{}/{}", cfg_dir, g_user_config_dir);

    // if directory does not exist create it
    // Wide filesystem calls: a narrow _mkdir/stat turns UTF-8 into mojibake on Windows 10 before 1903.
    {
        std::error_code createError;
        if (!EnsureDirectoryUtf8(mc2_conf_dir, createError)) {
            MC2_LOG(Core, Debug, "user data directory {}: {}", mc2::fmt::safe(mc2_conf_dir), mc2::fmt::safe(createError.message().c_str()));
            g_userDataFailure = std::string("The folder for your saves and settings could not be created:\n\n") + mc2_conf_dir +
                "\n\n" + createError.message();
            mc2_conf_dirOwner.reset();
            return false;
        }
    }

    size_t conf_len = strlen(mc2_conf_dir);
    if (conf_len >= len) {
        g_userDataFailure = std::string("The folder for your saves and settings has a path that is too long:\n\n") + mc2_conf_dir;
        return false;
    }

    strncpy(user_dir.data(), mc2_conf_dir, conf_len);
    user_dir[conf_len] = '\0';
    mc2_conf_dirOwner.reset();
    return true;
#endif
}

} // namespace mc2::platform
