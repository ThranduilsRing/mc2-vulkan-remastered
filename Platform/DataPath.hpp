// Data-file path seam: every read of a stock/mod data file that does not go through File::open
// (plain fopen / ifstream / stb) opens it through here so a Linux or macOS install whose files are
// not in the Windows spelling (Data/Missions/MC2_01.FIT, System.CFG) still resolves.
// Windows: identity (the file system is already case-insensitive); no behaviour change.
// New raw fopen/ifstream of a data path is banned by scripts/check-data-path-seam.py.
#pragma once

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
// scan. A miss re-lists the directory only when its mtime changed. Ambiguous case aliases (two
// entries folding to the same name) are never guessed between; an exact match always wins.
// Not synchronised: ResolveDataPath() owns the process-wide instance and locks around it.
class CaseIndex {
public:
    // Path with each existing component replaced by its on-disk spelling; unmatched components are kept.
    std::string Resolve(std::string_view path);
    void Clear();
    // Directory listings performed so far (test hook for the cache contract).
    std::size_t Scans() const { return scans_; }

private:
    struct Dir {
        std::filesystem::file_time_type stamp;
        std::unordered_map<std::string, std::vector<std::string>> byLower;
    };
    const Dir* Lookup(const std::filesystem::path& dir, bool refresh);
    std::unordered_map<std::string, Dir> dirs_;
    std::size_t scans_ = 0;
};

// Windows: path unchanged. POSIX: path unchanged when it exists, otherwise case-folded via the shared index.
std::string ResolveDataPath(std::string_view path);

// fopen / ifstream with ResolveDataPath applied. Write modes are passed through unresolved.
std::FILE* OpenData(const char* path, const char* mode = "rb");
std::ifstream OpenDataStream(const std::filesystem::path& path, std::ios::openmode mode = std::ios::in);

// Stock files the game cannot start without, relative to `root`, that are absent (empty = complete).
// Names are matched case-insensitively on POSIX.
std::vector<std::string> MissingStockFiles(const std::filesystem::path& root);
// One readable message naming the install folder and the missing files.
std::string StockMissingMessage(const std::filesystem::path& root, const std::vector<std::string>& missing);

} // namespace mc2::platform
