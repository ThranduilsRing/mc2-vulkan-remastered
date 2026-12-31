// Data-file path seam: every read of a stock/mod data file that does not go through File::open
// (plain fopen / ifstream / stb) opens it through here so a Linux or macOS install whose files are
// not in the Windows spelling (Data/Missions/MC2_01.FIT, System.CFG) still resolves.
// Windows: identity (the file system is already case-insensitive); no behaviour change.
// New raw fopen/ifstream of a data path is banned by scripts/check-data-path-seam.py.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mc2::platform {

// Case-insensitive path resolver with a per-directory cache: each directory is listed once into a
// lower-case -> actual-name map, so a lookup is a hash probe per component instead of a directory
// scan. An exact on-disk spelling always wins (one stat, as the OS would do). A case-folded hit is
// verified with a stat, and a miss re-lists a directory that changed (or changed within `settle`,
// where file-time granularity cannot tell). Ambiguous case aliases are never guessed between.
// Not synchronised: ResolveDataPath() owns the process-wide instance and locks around it.
class CaseIndex {
public:
    explicit CaseIndex(std::chrono::milliseconds settle = std::chrono::milliseconds(2000)) : settle_(settle) {}
    // Path with each existing component replaced by its on-disk spelling; unmatched components are kept.
    std::string Resolve(std::string_view path);
    // True only when the cached folder listing says the name is absent (a present name is still opened/statted by the caller).
    bool SurelyAbsent(std::string_view path);
    // A file the game just wrote: keep a cached folder listing from hiding it.
    void NoteFileAdded(std::string_view path);
    void Clear();
    // Directory listings performed so far (test hook for the cache contract).
    std::size_t Scans() const { return scans_; }
    std::size_t Folders() const { return dirs_.size(); }

private:
    struct Dir {
        std::filesystem::file_time_type stamp;
        std::unordered_map<std::string, std::vector<std::string>> byLower;
        bool absent = false;
        bool partial = false; // enumeration failed partway or has non-ASCII names: never proof of absence
    };
    enum class Refresh { Never, IfChanged, Force };
    const Dir* Lookup(const std::filesystem::path& dir, Refresh refresh);
    const std::vector<std::string>* Names(const std::filesystem::path& dir, const std::string& name, Refresh refresh);
    std::unordered_map<std::string, Dir> dirs_;
    std::size_t scans_ = 0;
    std::chrono::milliseconds settle_;
};

// Windows: path unchanged. POSIX: path unchanged when it exists, otherwise case-folded via the shared index.
std::string ResolveDataPath(std::string_view path);

// Wine/Proton detection: the crash report's ntdll wine_get_version probe, shared by the miss index.
const char* WineVersion();
bool RunningUnderWine();
// True only under Wine when a cached folder listing proves the loose path absent; always false elsewhere.
bool LoosePathSureAbsent(std::string_view path);
// Keeps the miss index current when the game itself writes a loose file.
void NoteLooseWrite(std::string_view path);
// One mission-load line when the miss index is active.
void LogMissIndexSummary();

// fopen / ifstream with ResolveDataPath applied. Write modes are passed through unresolved.
std::FILE* OpenData(const char* path, const char* mode = "rb");
std::ifstream OpenDataStream(const std::filesystem::path& path, std::ios::openmode mode = std::ios::in);

// Stock files or content sources the game cannot start without, relative to `root`, that are absent (empty = complete).
// Names are matched case-insensitively on POSIX.
std::vector<std::string> MissingStockFiles(const std::filesystem::path& root);
// One readable message naming the install folder and the missing files.
std::string StockMissingMessage(const std::filesystem::path& root, const std::vector<std::string>& missing);

} // namespace mc2::platform
