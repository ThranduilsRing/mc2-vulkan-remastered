#pragma once
// Startup sweep of the per-user cache (<user>/cache). One directory is shared by every install and build on the machine, so
// a family an older build wrote and no current build reads (the 4.8 GB terrain/ground_classes orphan) would grow forever.
// Removes: any directory under cache/ that is not a known family, any subdirectory under cache/terrain, then the oldest
// files of the whole cache until it fits maxBytes. Never touches anything outside <root>/cache (saves live elsewhere).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace mc2cache {

// True for symlinks and Windows reparse points (junctions, mount points). is_directory() follows both, so a link must be
// recognised before any traversal or remove_all: the sweep never enters, measures or deletes through a link.
inline bool isLinkOrReparse(const std::filesystem::path& p) {
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(p, ec);
    if (std::filesystem::is_symlink(st) || st.type() == std::filesystem::file_type::junction) return true;
#ifdef _WIN32
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT)) return true;
#endif
    return false;
}

struct UserCacheSweep {
    uint64_t removedFiles = 0, removedBytes = 0;
    std::vector<std::string> removedFamilies;
};

inline constexpr std::string_view kUserCacheFamilies[] = {"terrain", "shadow", "icons"};
inline constexpr uint64_t kUserCacheMaxBytes = 12ull << 30;

inline uint64_t treeBytes(const std::filesystem::path& p) {
    std::error_code ec;
    uint64_t total = 0;
    for (std::filesystem::recursive_directory_iterator it(p, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        if (isLinkOrReparse(it->path())) { it.disable_recursion_pending(); continue; }
        if (it->is_regular_file(ec)) total += it->file_size(ec);
    }
    return total;
}

inline UserCacheSweep sweepUserCache(const std::filesystem::path& userRoot, uint64_t maxBytes = kUserCacheMaxBytes) {
    namespace fs = std::filesystem;
    UserCacheSweep out;
    std::error_code ec;
    const fs::path cache = userRoot / "cache";
    if (isLinkOrReparse(cache)) { std::fprintf(stderr, "[cache-sweep] %s is a link/junction: sweep skipped\n", cache.string().c_str()); return out; }
    if (!fs::is_directory(cache, ec)) return out;
    const bool terrainLinked = isLinkOrReparse(cache / "terrain");
    if (terrainLinked) std::fprintf(stderr, "[cache-sweep] %s is a link/junction: terrain sweep skipped\n", (cache / "terrain").string().c_str());
    const auto drop = [&](const fs::path& p) {
        if (isLinkOrReparse(p)) return;
        const uint64_t bytes = fs::is_directory(p, ec) ? treeBytes(p) : fs::file_size(p, ec);
        if (fs::remove_all(p, ec) > 0 && !ec) { ++out.removedFiles; out.removedBytes += bytes; out.removedFamilies.push_back(fs::relative(p, cache, ec).generic_string()); }
    };
    std::vector<fs::path> orphans;
    for (const auto& e : fs::directory_iterator(cache, ec)) {
        const std::string name = e.path().filename().string();
        const bool known = std::find(std::begin(kUserCacheFamilies), std::end(kUserCacheFamilies), name) != std::end(kUserCacheFamilies);
        if (!known && e.is_directory(ec) && !isLinkOrReparse(e.path())) orphans.push_back(e.path());
    }
    if (!terrainLinked && fs::is_directory(cache / "terrain", ec))
        for (const auto& e : fs::directory_iterator(cache / "terrain", ec))
            if (e.is_directory(ec) && !isLinkOrReparse(e.path())) orphans.push_back(e.path());
    for (const auto& p : orphans) drop(p);

    struct Item { fs::path path; fs::file_time_type time; uint64_t size; };
    std::vector<Item> files;
    uint64_t total = 0;
    for (fs::recursive_directory_iterator it(cache, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        if (isLinkOrReparse(it->path())) { it.disable_recursion_pending(); continue; }
        if (it->is_regular_file(ec)) {
            const uint64_t size = it->file_size(ec);
            files.push_back({it->path(), it->last_write_time(ec), size});
            total += size;
        }
    }
    std::sort(files.begin(), files.end(), [](const Item& a, const Item& b) { return a.time < b.time; });
    for (const auto& f : files) {
        if (total <= maxBytes) break;
        if (fs::remove(f.path, ec)) { total -= f.size; ++out.removedFiles; out.removedBytes += f.size; }
    }
    return out;
}

}  // namespace mc2cache
