#include "Clock.hpp"
#include "DataPath.hpp"
#include "Dialog.hpp"
#include "FileSystem.hpp"
#include "Input.hpp"
#include "Process.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>
#include <memory>

namespace mc2::platform {
std::vector<std::string> GlobLooseFiles(const char* directory, const char* pattern) {
#ifdef _WIN32
    constexpr SDL_GlobFlags flags = SDL_GLOB_CASEINSENSITIVE;
#else
    constexpr SDL_GlobFlags flags = 0;
#endif
    int count = 0;
    const std::string native = ResolveDataPath(directory);   // a re-cased install lists as its on-disk spelling
    std::unique_ptr<char*, decltype(&SDL_free)> names(SDL_GlobDirectory(native.c_str(), pattern, flags, &count), SDL_free);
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

bool QueryPath(const char* path, PathInfo* result)
{
    if (LoosePathSureAbsent(path)) return false;
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(ResolveDataPath(path).c_str(), result ? &info : nullptr))
        return false;
    if (result) {
        result->type = info.type == SDL_PATHTYPE_FILE ? PathType::File :
                       info.type == SDL_PATHTYPE_DIRECTORY ? PathType::Directory : PathType::Other;
        result->modified = info.modify_time;
        result->size = info.size;
    }
    return true;
}

#ifndef _WIN32
// POSIX stat is a cheap inode read, so the glob + per-entry query is already one pass; Win32 lists natively (win32/System.cpp).
std::vector<DirectoryEntry> ListDirectory(const char* directory)
{
    std::vector<DirectoryEntry> entries;
    std::string base = directory ? directory : "";
    if (!base.empty() && base.back() != '/') base += '/';
    for (auto& leaf : GlobLooseFiles(base.c_str(), "*")) {
        DirectoryEntry entry{std::move(leaf), {}};
        if (QueryPath((base + entry.name).c_str(), &entry.info))
            entries.push_back(std::move(entry));
    }
    return entries;
}
#endif

bool IsLooseFile(const char* path)
{
    PathInfo info;
    return QueryPath(path, &info) && info.type == PathType::File;
}

bool RemovePath(const char* path) { return SDL_RemovePath(path); }

const char* ExecutableDirectory() { return SDL_GetBasePath(); }

bool ReadLooseFile(const char* path, void* buffer, std::size_t capacity, std::size_t& size)
{
    if (LoosePathSureAbsent(path)) return false;
    SDL_IOStream* file = SDL_IOFromFile(ResolveDataPath(path).c_str(), "rb");
    if (!file)
        return false;
    size = SDL_ReadIO(file, buffer, capacity);
    SDL_CloseIO(file);
    return true;
}

std::uint64_t TicksMilliseconds() { return SDL_GetTicks(); }
bool OpenUrl(const char* url) { return SDL_OpenURL(url); }

int ScanCode(Key key)
{
    constexpr SDL_Scancode codes[] = {
        SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT,
        SDL_SCANCODE_LALT, SDL_SCANCODE_RALT, SDL_SCANCODE_F, SDL_SCANCODE_G,
        SDL_SCANCODE_GRAVE, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8, SDL_SCANCODE_SPACE,
    };
    return codes[static_cast<unsigned>(key)];
}

SDL_Cursor* CreateColorCursor(int width, int height, void* rgba, int hotX, int hotY, const char** error)
{
    SDL_Surface* surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, rgba, width * 4);
    if (!surface)
        return nullptr;
    SDL_Cursor* cursor = SDL_CreateColorCursor(surface, hotX, hotY);
    SDL_DestroySurface(surface);
    if (!cursor)
        *error = SDL_GetError();
    return cursor;
}

void DestroyCursor(SDL_Cursor* cursor) { SDL_DestroyCursor(cursor); }

void PickSaveFile(const char* startDirectory, void (*picked)(const char* path))
{
    using Callback = void (*)(const char*);
    static const SDL_DialogFileFilter filters[] = {
        {"MechCommander 2 saves", "fit"}, {"All files", "*"},
    };
    SDL_ShowOpenFileDialog(
        [](void* userdata, const char* const* files, int) {
            std::unique_ptr<Callback> callback(static_cast<Callback*>(userdata));
            (*callback)(files ? files[0] : nullptr);
        },
        new Callback(picked), nullptr, filters, 2, startDirectory, false);
}

void PickSaveTarget(const char* startDirectory, const char* suggestedName, void (*picked)(const char* path))
{
    using Callback = void (*)(const char*);
    static const SDL_DialogFileFilter filters[] = {
        {"MechCommander 2 saves", "fit"}, {"All files", "*"},
    };
    std::string location = startDirectory ? startDirectory : "";
    if (!location.empty() && location.back() != '/' && location.back() != '\\') location += '/';
    location += suggestedName ? suggestedName : "";
    SDL_ShowSaveFileDialog(
        [](void* userdata, const char* const* files, int) {
            std::unique_ptr<Callback> callback(static_cast<Callback*>(userdata));
            (*callback)(files ? files[0] : nullptr);
        },
        new Callback(picked), nullptr, filters, 2, location.empty() ? nullptr : location.c_str());
}

void PickFolder(const char* startDirectory, void (*picked)(const char* path))
{
    using Callback = void (*)(const char*);
    SDL_ShowOpenFolderDialog(
        [](void* userdata, const char* const* files, int) {
            std::unique_ptr<Callback> callback(static_cast<Callback*>(userdata));
            (*callback)(files ? files[0] : nullptr);
        },
        new Callback(picked), nullptr, startDirectory, false);
}
}
