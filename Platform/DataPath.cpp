#include "Platform/DataPath.hpp"

#include <algorithm>
#include <mutex>
#include <system_error>

#ifdef PLATFORM_WINDOWS
#include <windows.h>
#else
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
std::string SwapAsciiCase(std::string_view s)
{
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        else if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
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
    const fs::path listed = dir.empty() ? fs::path(".") : dir;
    auto it = dirs_.find(key);
    if (it != dirs_.end() && refresh != Refresh::Force) {
        if (refresh == Refresh::Never) return &it->second;
        std::error_code ec;
        const fs::path parent = listed.parent_path();
        const fs::path watched = it->second.absent ? (parent.empty() ? fs::path(".") : parent) : listed;
        const auto stamp = fs::last_write_time(watched, ec);
        const bool settled = stamp < fs::file_time_type::clock::now() - settle_;
        if (!ec && stamp == it->second.stamp && settled) return &it->second;
    }
    Dir fresh;
    std::error_code ec;
    fresh.stamp = fs::last_write_time(listed, ec);
    if (ec) {
        if (ec != std::errc::no_such_file_or_directory && ec != std::errc::not_a_directory) return nullptr; // unknown, not absent
        // An absent folder is remembered through its parent's stamp; a created folder changes that stamp.
        const fs::path parent = listed.parent_path();
        const fs::path watched = parent.empty() ? fs::path(".") : parent;
        std::error_code parentEc;
        fresh.stamp = fs::last_write_time(watched, parentEc);
        if (parentEc) return nullptr;
        fresh.absent = true;
        return &(dirs_[key] = std::move(fresh));
    }
    ec.clear();
    ++scans_;
    for (fs::directory_iterator entries(listed, ec), end; !ec && entries != end; entries.increment(ec)) {
        bool wide = false;
        for (const auto c : entries->path().filename().native())
            if (c < 0 || c > 0x7F) wide = true;
        if (wide) {
            fresh.partial = true; // Wine matches non-ASCII case too: this list cannot prove absence
#ifdef PLATFORM_WINDOWS
            continue;             // .string() may throw for such a name
#endif
        }
        std::string name = entries->path().filename().string();
        fresh.byLower[FoldAscii(name)].push_back(std::move(name));
    }
    if (ec && fresh.byLower.empty()) {
        dirs_.erase(key);
        return nullptr; // unreadable directory: not cached
    }
    // A scan that failed partway keeps what it found, but never matches a directory stamp: the next IfChanged lookup scans again.
    if (ec) {
        fresh.stamp = (fs::file_time_type::min)();
        fresh.partial = true;
    }
    return &(dirs_[key] = std::move(fresh));
}

bool CaseIndex::SurelyAbsent(std::string_view input)
{
    if (input.empty()) return false;
    std::string normalized(input);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const fs::path path(normalized);
    const std::string name = path.filename().string();
    if (name.empty() || name == "." || name == "..") return false;
    const fs::path dir = path.parent_path();
    const Dir* listing = Lookup(dir, Refresh::Never);
    if (!listing) return false;
    // Wine folds non-ASCII case too; the listing only folds ASCII, so such names are never answered from it.
    for (const char c : name)
        if (static_cast<unsigned char>(c) >= 0x80) return false;
    const std::string folded = FoldAscii(name);
    if (!listing->absent && listing->byLower.find(folded) != listing->byLower.end()) return false;
    listing = Lookup(dir, Refresh::IfChanged);
    if (!listing || listing->partial) return false;
    if (listing->absent) return true;
    return listing->byLower.find(folded) == listing->byLower.end();
}

void CaseIndex::NoteFileAdded(std::string_view input)
{
    if (input.empty()) return;
    std::string normalized(input);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const fs::path path(normalized);
    const std::string name = path.filename().string();
    if (name.empty() || name == "." || name == "..") return;
    const fs::path dir = path.parent_path();
    const std::string key = dir.empty() ? std::string(".") : dir.generic_string();
    auto it = dirs_.find(key);
    if (it == dirs_.end()) return;
    // Drop the listing: advancing its stamp would also hide files added by others; the next lookup scans again.
    dirs_.erase(it);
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
        // A case-insensitive disk under a POSIX system (macOS) also answers for the other spelling: then the listing decides.
        const bool exact = kStatIsCaseExact && fs::exists(result / part, ec);
        if (exact) {
            // Only when the other spelling is the very same file does the disk fold case; a distinct alias keeps the exact spelling.
            const std::string swapped = SwapAsciiCase(name);
            const bool folds = swapped != name && fs::equivalent(result / part, result / swapped, ec);
            if (!folds) { result /= part; continue; }
        }
        const auto* names = Names(result, name, Refresh::Never);
        // A cached hit must still exist, a cached miss must still be a miss.
        if (names && names->size() == 1 && !fs::exists(result / names->front(), ec))
            names = Names(result, name, Refresh::Force);
        else if (!names)
            names = Names(result, name, Refresh::IfChanged);
        if (names && names->size() == 1) { result /= names->front(); continue; }
        if (exact) { result /= part; continue; } // real aliases, or no listing: the spelling that exists as asked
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

namespace {
#ifdef PLATFORM_WINDOWS
const char* ProbeWineVersion()
{
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return nullptr;
    using Fn = const char* (__cdecl*)();
    const auto get = reinterpret_cast<Fn>(GetProcAddress(ntdll, "wine_get_version"));
    if (!get) return nullptr;
    const char* version = nullptr;
    __try { version = get(); } __except (EXCEPTION_EXECUTE_HANDLER) { version = nullptr; }
    return version && version[0] ? version : nullptr;
}
#else
const char* ProbeWineVersion() { return nullptr; }
#endif

bool IndexableLoosePath(std::string_view path)
{
    if (path.empty() || path.find('\0') != std::string_view::npos || path.find("..") != std::string_view::npos) return false;
    if (path.size() > 1 && path[1] == ':') return false;
    if (path[0] == '/' || path[0] == '\\') return false;
    return true;
}

struct MissIndex {
    std::mutex lock;
    CaseIndex index;
    std::size_t answered = 0;
};

MissIndex& missIndex()
{
    static MissIndex state;
    return state;
}
} // namespace

const char* WineVersion()
{
    static const char* version = ProbeWineVersion();
    return version;
}

bool RunningUnderWine() { return WineVersion() != nullptr; }

bool LoosePathSureAbsent(std::string_view path)
{
#ifdef PLATFORM_WINDOWS
    if (!RunningUnderWine() || !IndexableLoosePath(path)) return false;
    MissIndex& state = missIndex();
    std::lock_guard<std::mutex> guard(state.lock);
    if (!state.index.SurelyAbsent(path)) return false;
    ++state.answered;
    return true;
#else
    (void)path;
    return false;
#endif
}

void NoteLooseWrite(std::string_view path)
{
#ifdef PLATFORM_WINDOWS
    if (!RunningUnderWine() || !IndexableLoosePath(path)) return;
    MissIndex& state = missIndex();
    std::lock_guard<std::mutex> guard(state.lock);
    state.index.NoteFileAdded(path);
#else
    (void)path;
#endif
}

void LogMissIndexSummary()
{
#ifdef PLATFORM_WINDOWS
    if (!RunningUnderWine()) return;
    MissIndex& state = missIndex();
    std::lock_guard<std::mutex> guard(state.lock);
    std::fprintf(stdout, "[MISS_INDEX v1] folders=%zu answered=%zu\n", state.index.Folders(), state.answered);
    std::fflush(stdout);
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
    static constexpr const char* kFsts[] = {"mission.fst", "tgl.fst", "textures.fst", "misc.fst", "effect.fst", "insignia.fst"};
    CaseIndex index; // fresh each call: this runs once, before anything else could have cached a listing
    std::vector<std::string> missing;
    std::error_code ec;
    const auto present = [&](const char* name) { return fs::is_regular_file(index.Resolve((root / name).generic_string()), ec); };
    if (!present("system.cfg")) missing.emplace_back("system.cfg");
    // The stock content is served by paks/stock.mc2pak (the release ships no FSTs); a classic install with every FST also starts.
    const bool stockPak = present("paks/stock.mc2pak");
    bool allFsts = true;
    for (const char* name : kFsts) allFsts = allFsts && present(name);
    if (!stockPak && !allFsts) missing.emplace_back("paks/stock.mc2pak (the stock game content; or the stock mission.fst, tgl.fst, textures.fst, misc.fst, effect.fst and insignia.fst)");
    // Building and tree textures: loose under data/tgl/128, or inside the loose-data pak.
    const fs::path tgl = index.Resolve((root / "data/tgl/128").generic_string());
    const bool tglLoose = fs::is_directory(tgl, ec) && fs::directory_iterator(tgl, ec) != fs::directory_iterator();
    if (!tglLoose && !present("paks/loose.mc2pak")) missing.emplace_back("data/tgl/128/ (building and tree textures)");
    // A packaged install keeps its sound in paks/sound.mc2pak; the archive loader skips an absent one silently. Loose data/sound
    // (a classic install, or a pak install that unpacked it) also serves the sound.
    if (stockPak && !present("paks/sound.mc2pak")) {
        const fs::path sound = index.Resolve((root / "data/sound").generic_string());
        const bool soundLoose = fs::is_directory(sound, ec) && fs::directory_iterator(sound, ec) != fs::directory_iterator();
        if (!soundLoose) missing.emplace_back("paks/sound.mc2pak (the game sound; in mc2-base-pt1.zip)");
    }
    return missing;
}

std::string StockMissingMessage(const fs::path& root, const std::vector<std::string>& missing)
{
    std::string text = "MechCommander 2 cannot start: required game files were not found.\n\nFolder searched (the working folder): ";
    std::error_code ec;
    const fs::path absolute = fs::absolute(root, ec);
    text += (ec ? root : absolute).lexically_normal().string();
    text += "\n\nMissing:\n";
    for (const std::string& name : missing) text += "  " + name + "\n";
    // Name every base archive that is absent and its zip, even one the game could start without (no sound.mc2pak is a silent game).
    CaseIndex index;
    static constexpr std::pair<const char*, const char*> kBasePaks[] = {{"paks/stock.mc2pak", "mc2-base-pt2.zip"}, {"paks/loose.mc2pak", "mc2-base-pt1.zip"}, {"paks/sound.mc2pak", "mc2-base-pt1.zip"}};
    std::string absent;
    for (const auto& [file, zip] : kBasePaks)
        if (!fs::is_regular_file(index.Resolve((root / file).generic_string()), ec)) absent += std::string("  ") + file + " (in " + zip + ")\n";
    if (!absent.empty()) text += "\nBase archives not found:\n" + absent;
    text += "\nThe game data is incomplete. Extract every game data zip of the release (mc2-base-pt1.zip and mc2-base-pt2.zip, "
            "on top of the engine files) into the folder above, or run the game from a folder that already contains them. "
            "mc2-update-*.zip alone is not the game: it only goes on top of the base zips. "
            "If you start the game from a shortcut, set its Start in folder to the game folder. "
            "File names are matched without regard to upper/lower case.";
    return text;
}

} // namespace mc2::platform
