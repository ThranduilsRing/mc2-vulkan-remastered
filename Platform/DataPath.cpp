#include "Platform/DataPath.hpp"

#include <algorithm>
#include <mutex>
#include <system_error>

#ifndef PLATFORM_WINDOWS
#include <unistd.h>
#endif

namespace mc2::platform {
namespace fs = std::filesystem;

namespace {
std::string FoldAscii(std::string_view s)
{
    std::string out(s);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
#ifdef PLATFORM_WINDOWS
constexpr bool kStatIsCaseExact = false;
#else
constexpr bool kStatIsCaseExact = true;
#endif
} // namespace

const CaseIndex::Dir* CaseIndex::Lookup(const fs::path& dir, Refresh refresh)
{
    const std::string key = dir.empty() ? std::string(".") : dir.generic_string();
    std::error_code ec;
    const fs::path listed = dir.empty() ? fs::path(".") : dir;
    auto it = dirs_.find(key);
    if (it != dirs_.end() && refresh != Refresh::Force) {
        if (refresh == Refresh::Never) return &it->second;
        const auto stamp = fs::last_write_time(listed, ec);
        const bool settled = stamp < fs::file_time_type::clock::now() - settle_;
        if (!ec && stamp == it->second.stamp && settled) return &it->second;
    }
    Dir fresh;
    fresh.stamp = fs::last_write_time(listed, ec);
    ec.clear();
    ++scans_;
    for (fs::directory_iterator entries(listed, ec), end; !ec && entries != end; entries.increment(ec)) {
        std::string name = entries->path().filename().string();
        fresh.byLower[FoldAscii(name)].push_back(std::move(name));
    }
    if (ec && fresh.byLower.empty()) {
        dirs_.erase(key);
        return nullptr; // unreadable or absent directory: not cached
    }
    return &(dirs_[key] = std::move(fresh));
}

const std::vector<std::string>* CaseIndex::Names(const fs::path& dir, const std::string& name, Refresh refresh)
{
    const Dir* listing = Lookup(dir, refresh);
    if (!listing) return nullptr;
    const auto hit = listing->byLower.find(FoldAscii(name));
    return hit == listing->byLower.end() ? nullptr : &hit->second;
}

std::string CaseIndex::Resolve(std::string_view input)
{
    std::string normalized(input);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const fs::path path(normalized);
    fs::path result = path.root_path();
    bool lost = false; // an unmatched parent: the rest is kept as given
    std::error_code ec;
    for (const auto& part : path.relative_path()) {
        const std::string name = part.string();
        if (lost || name.empty() || name == "." || name == "..") { result /= part; continue; }
        // Exact spelling wins by stat, but only where stat is case-exact: NTFS answers for any casing, so there the cached listing
        // supplies the on-disk spelling and Resolve returns the same canonical path on every platform.
        if (kStatIsCaseExact && fs::exists(result / part, ec)) { result /= part; continue; }
        const auto* names = Names(result, name, Refresh::Never);
        // A cached hit must still exist, a cached miss must still be a miss.
        if (names && names->size() == 1 && !fs::exists(result / names->front(), ec))
            names = Names(result, name, Refresh::Force);
        else if (!names)
            names = Names(result, name, Refresh::IfChanged);
        if (names && names->size() == 1) { result /= names->front(); continue; }
        lost = true; // unmatched, or case aliases: never guess between them
        result /= part;
    }
    return result.string();
}

void CaseIndex::Clear()
{
    dirs_.clear();
}

std::string ResolveDataPath(std::string_view path)
{
#ifdef PLATFORM_WINDOWS
    return std::string(path);
#else
    std::string s(path);
    if (::access(s.c_str(), F_OK) == 0) return s;
    static std::mutex lock;
    static CaseIndex index;
    std::lock_guard<std::mutex> guard(lock);
    return index.Resolve(s);
#endif
}

std::FILE* OpenData(const char* path, const char* mode)
{
    if (!path) return nullptr;
    // Only read opens consult the index; creating a file must use the spelling the caller gave.
    const bool reading = mode && mode[0] == 'r' && std::string_view(mode).find('+') == std::string_view::npos;
    return std::fopen(reading ? ResolveDataPath(path).c_str() : path, mode ? mode : "rb");
}

std::ifstream OpenDataStream(const fs::path& path, std::ios::openmode mode)
{
    return std::ifstream(fs::path(ResolveDataPath(path.string())), mode);
}

std::vector<std::string> MissingStockFiles(const fs::path& root)
{
    static constexpr const char* kFiles[] = {
        "system.cfg", "mission.fst", "tgl.fst", "textures.fst", "misc.fst", "effect.fst", "insignia.fst",
    };
    CaseIndex index; // fresh each call: this runs once, before anything else could have cached a listing
    std::vector<std::string> missing;
    std::error_code ec;
    for (const char* name : kFiles) {
        const fs::path found = index.Resolve((root / name).generic_string());
        if (!fs::is_regular_file(found, ec)) missing.emplace_back(name);
    }
    const fs::path tgl = index.Resolve((root / "data/tgl/128").generic_string());
    if (!fs::is_directory(tgl, ec) || fs::directory_iterator(tgl, ec) == fs::directory_iterator())
        missing.emplace_back("data/tgl/128/ (building and tree textures)");
    return missing;
}

std::string StockMissingMessage(const fs::path& root, const std::vector<std::string>& missing)
{
    std::string text = "MechCommander 2 cannot start: required game files were not found.\n\nGame folder: ";
    std::error_code ec;
    const fs::path absolute = fs::absolute(root, ec);
    text += (ec ? root : absolute).lexically_normal().string();
    text += "\n\nMissing:\n";
    for (const std::string& name : missing) text += "  " + name + "\n";
    text += "\nThe engine runs on top of a stock MechCommander 2 install. Copy these files from your "
            "MechCommander 2 game folder into the folder above (names are matched without regard to "
            "upper/lower case), or run the game from a folder that already contains them.";
    return text;
}

} // namespace mc2::platform
