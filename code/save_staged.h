#pragma once
// Staged save: the file is written beside the target and moved over it only when complete, so a failed create,
// write or replace never costs the player the save it would have replaced. The steps are passed in so the sequence is testable
// without game state; call sites pass createWithCase / LogisticsData::save / ReplaceNativeFile / RemovePath.
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include "Platform/Process.hpp"
#include "platform_str.h"
#include <string>
#include <string_view>
#include <cstdint>
#include <vector>
#include <string.h>
#include "utils/mc2log.h"
#include "../mclib/mc2fmt.h"

namespace mc2 {

// create(scratch) -> true when the scratch file is open; write() -> 0 on success; close() -> true when every write and the close took (File::writeFailed); replace(scratch, final) -> true on
// success; remove(scratch) deletes the scratch file. Returns true when the target now holds the new save.
template <class Create, class Write, class Close, class Replace, class Remove>
bool saveStaged(std::string_view finalPath, Create&& create, Write&& write, Close&& close, Replace&& replace, Remove&& remove)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string prefix = std::string(finalPath.substr(0, finalPath.find_last_of("/\\") + 1)) +
        "mc2-" + std::to_string(platform::ProcessId()) + "-" + std::to_string(stamp);
    std::string scratch;
    for (int i = 0; ; ++i) {
        scratch = prefix + "-" + std::to_string(i) + ".tmp";
        if (auto* reserved = std::fopen(scratch.c_str(), "wbx")) {
            if (std::fclose(reserved) != 0) { remove(scratch); return false; }
            break;
        }
        if (errno != EEXIST || i == 63) return false;
    }
    if (!create(scratch))
    {
        remove(scratch);
        MC2_LOG(Io, Error, "save: couldn't open {}; the previous save is untouched", mc2::fmt::safe(scratch.c_str()));
        return false;
    }
    long rc = -1;
    try { rc = write(); }
    catch (const std::exception& e) { MC2_LOG(Io, Error, "save: writer threw ({}); the previous save is untouched", e.what()); }
    catch (...) { MC2_LOG(Io, Error, "save: writer threw; the previous save is untouched"); }
    const bool closeOk = close();
    if (rc == 0 && closeOk && replace(scratch, std::string(finalPath)))
        return true;
    MC2_LOG(Io, Error, "save: writing {} failed (code {}, close {}); the previous save is untouched", mc2::fmt::safe(std::string(finalPath).c_str()), rc, closeOk ? "ok" : "failed");
    remove(scratch);
    return false;
}

// Puts a set-aside original ("<final>.old") back over finalPath. replace(from, to) -> true on success; remove(path) deletes a file.
// The .old copy is deleted only after the restore took; when it fails both copies stay and the log names the .old file.
template <class Replace, class Remove>
bool restoreSetAside(std::string_view backupPath, std::string_view finalPath, Replace&& replace, Remove&& remove)
{
    const std::string backup( backupPath );
    if (replace(backup, std::string(finalPath)))
    {
        remove(backup);
        return true;
    }
    MC2_LOG(Io, Error, "save: couldn't restore {}; the previous file is still in {}", mc2::fmt::safe(std::string(finalPath).c_str()), mc2::fmt::safe(backup.c_str()));
    return false;
}

// The final mission name of a Save As: what was typed, with ".pak" added unless it already ends so (raid.v2 -> raid.v2.pak).
inline std::string finalPakName(std::string typed)
{
    if (typed.size() < 4 || S_stricmp(typed.c_str() + typed.size() - 4, ".pak") != 0)
        typed += ".pak";
    return typed;
}

// A Save As stem ending in ".tga" (any case) is refused: FullPathFileName adds no suffix a name already ends in, so raid.height.tga would merge two terrain files.
inline bool saveAsStemRefused(const char* stem)
{
    const size_t n = std::strlen(stem);
    return n >= 4 && S_stricmp(stem + n - 4, ".tga") == 0;
}

// Whether Save As asks before replacing: the file dialog already asked about a .pak it was given as typed, but never about the .fit,
// nor about terrain files that exist while the mission itself does not (they belong to another mission, e.g. raid.height.tga vs raid).
inline bool saveAsAsks(bool nameChanged, bool pakExists, bool fitExists, bool companionExists)
{
    return fitExists || (nameChanged && pakExists) || (companionExists && !pakExists);
}

// The objects of a group action, found by stable instance id and all before any is changed (positions of a moved group overlap).
template <class Obj, class Lists>
std::vector<Obj*> targetsByInstanceId(const std::vector<std::uint64_t>& ids, const Lists& lists)
{
    std::vector<Obj*> out;
    for (const std::uint64_t id : ids)
    {
        Obj* found = nullptr;
        for (const auto& list : lists)
            for (Obj* p : list)
                if (!found && p && p->instanceId() == id)
                    found = p;
        out.push_back(found);
    }
    return out;
}

// Runs f(target, index) for every target of a group action, in order; the index pairs it with its saved state.
template <class Obj, class F>
void applyToTargets(const std::vector<Obj*>& targets, F&& f)
{
    for (size_t n = 0; n < targets.size(); ++n)
        f(targets[n], n);
}

// The .fit beside a mission file: the last extension of the file name (not of a folder) becomes ".fit"; open and save both use it.
inline std::string finalFitName(std::string pak)
{
    const size_t dot = pak.find_last_of('.');
    const size_t slash = pak.find_last_of("\\/");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
        return pak + ".fit";
    return pak.substr(0, dot) + ".fit";
}

// The file an export may write for the name the system dialog confirmed: a name with an ending is taken as it is (the dialog asked
// before replacing it); a bare name gets ".fit", but never over an existing "<name>.fit" the dialog did not ask about (empty = refused).
inline std::filesystem::path exportTargetFor(std::filesystem::path picked)
{
    if (picked.has_extension()) return picked;
    picked += ".fit";
    std::error_code ec;
    return std::filesystem::exists(picked, ec) ? std::filesystem::path() : picked;
}

// Export of a save: copies `from` byte for byte beside `to` under a temporary name, compares the size and renames it over `to`.
// `from` is only read. Returns "" on success, else one line saying why; no temporary file stays.
inline std::string exportSaveCopy(const std::filesystem::path& from, const std::filesystem::path& to,
                           const std::function<void(std::ofstream&)>& afterWrite = {})
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::equivalent(from, to, ec) || fs::absolute(from, ec).lexically_normal() == fs::absolute(to, ec).lexically_normal())
        return "The target is the save itself";
    const auto size = fs::file_size(from, ec);
    if (ec) return "The save cannot be read";
    fs::path temp = to;
    temp += ".mc2-export.tmp";
    const auto fail = [&](const char* why) { std::error_code ignore; fs::remove(temp, ignore); return std::string(why); };
    {
        std::ifstream in(from, std::ios::binary);	// path-audit: loose-only
        if (!in) return "The save cannot be read";
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);	// path-audit: loose-only
        if (!out) return "The target cannot be written";
        if (size) out << in.rdbuf();
        if (afterWrite) afterWrite(out);   // test seam: lets a write fail after the open
        out.flush();
        // Windows cannot remove a file this stream still holds open, so close it before fail() removes it.
        const bool good = static_cast<bool>(out);
        out.close();
        if (!good) return fail("The target cannot be written (disk full?)");
    }
    const auto written = fs::file_size(temp, ec);
    if (ec || written != size) return fail("The copy is incomplete");
    fs::rename(temp, to, ec);
    if (ec) return fail("The target cannot be replaced");
    return {};
}

} // namespace mc2
