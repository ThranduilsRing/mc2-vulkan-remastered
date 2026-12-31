// cook_cache.cpp -- see the header.
#include "cook_cache.h"
#include "mc2fmt.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>

#include <SDL3/SDL_filesystem.h>

#include "Platform/FileSystem.hpp"
#include "Platform/DataPath.hpp"

namespace mc2cache {

namespace {
// Per (dir, kind): entries known after the last directory scan. A map load writes hundreds of entries; rescanning the
// directory per write made that O(n^2). The scan runs on the first write and again only once the count passes maxFiles or the bytes pass the budget.
std::mutex g_sweepMutex;
struct Known { size_t files = 0; uint64_t bytes = 0; };
std::map<std::string, Known> g_knownEntries;
std::atomic<uint32_t> g_sweepCount{0};
}  // namespace

uint32_t sweepCountForTest() { return g_sweepCount.load(); }

std::filesystem::path entryPath(std::string_view dir, const CacheKind& kind, uint64_t key) {
    char hex[20];
    mc2::fmt::to_buf(hex, "{:016x}", key);
    std::string name(kind.prefix);
    name += hex;
    name += kind.ext;
    const auto path = std::filesystem::path(dir) / name;
    return dir.starts_with("cache/") ? mc2::platform::runtimeCacheRoot / path : path;
}

std::optional<std::vector<uint8_t>> readEntry(std::string_view dir, const CacheKind& kind, uint64_t key) {
    if (dir.empty() || key == 0) return {};
    const auto path = entryPath(dir, kind, key);
    if (mc2::platform::LoosePathSureAbsent(path.string())) return {};
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || (kind.maxBytes != 0 && size > kind.maxBytes)) return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    std::FILE* f = std::fopen(path.string().c_str(), "rb");
    if (!f) return {};
    const bool read = std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
    std::fclose(f);
    if (!read) return {};
    // A hit makes the entry recently used, so eviction in writeEntry is LRU, not FIFO.
    // Best effort: a read-only or locked file still returns its bytes. A hardlinked entry (lane and mod installs share the
    // E: cook cache by link) is NOT touched: the mtime lives in the shared inode, so touching it would change the size+mtime
    // key the deploy's InodeSums (scripts/kit_payload.py) trusts for every other link. Such an entry keeps its write time.
    std::error_code linkEc;
    // Skip the touch for an entry used in the last hour: eviction order only needs coarse recency, and a hit-path
    // metadata write per entry (hundreds per mission load) is an NTFS journal write each.
    if (std::filesystem::hard_link_count(path, linkEc) == 1 && !linkEc) {
        std::error_code touchEc;
        const auto now = std::filesystem::file_time_type::clock::now();
        const auto stamp = std::filesystem::last_write_time(path, touchEc);
        // Big entries of a byte-budgeted kind (a shadow mask is 50 MB or more) touch on every hit: two missions played in turn within the hour
        // must not look equally old to the byte sweep.
        if (touchEc || (kind.budgetBytes != 0 && size > (1u << 20)) || now - stamp > std::chrono::hours(1)) {
            touchEc.clear();
            std::filesystem::last_write_time(path, now, touchEc);
        }
    }
    return bytes;
}

bool writeEntry(std::string_view dir, const CacheKind& kind, uint64_t key, std::span<const uint8_t> bytes) {
    if (dir.empty() || bytes.empty()) return false;
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto path = entryPath(dir, kind, key);
    const auto dirPath = path.parent_path();
    fs::create_directories(dirPath, ec);
    static std::atomic<uint32_t> counter{0};
    auto tmp = path;
    tmp += ".tmp" + std::to_string(counter.fetch_add(1)) + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::FILE* f = std::fopen(tmp.string().c_str(), "wb");
    if (!f) return false;
    const bool wrote = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    const bool closed = std::fclose(f) == 0;
    if (!wrote || !closed) { fs::remove(tmp, ec); return false; }
    // Replace an older cooked entry only after its new contents are complete.
    if (!SDL_RenamePath(reinterpret_cast<const char*>(tmp.u8string().c_str()),
                        reinterpret_cast<const char*>(path.u8string().c_str()))) {
        fs::remove(tmp, ec);
        // A co-op peer may be reading the identical entry without delete sharing.
        const auto published = readEntry(dir, kind, key);
        return published && std::ranges::equal(*published, bytes);
    }
    mc2::platform::NoteLooseWrite(path.string());
    // Bound disk use per kind: keep the newest maxFiles entries, sweep this kind's stale temp files.
    const std::string tracker = std::string(dir) + '|' + std::string(kind.prefix);
    {
        std::lock_guard lock(g_sweepMutex);
        if (const auto it = g_knownEntries.find(tracker); it != g_knownEntries.end()) {
            auto& [name, known] = *it;
            known.files += 1;
            known.bytes += bytes.size();
            if (known.files <= kind.maxFiles && (kind.budgetBytes == 0 || known.bytes <= kind.budgetBytes)) return true;
        }
    }
    g_sweepCount.fetch_add(1);
    struct Entry { fs::file_time_type time; fs::path path; uint64_t size; };
    std::vector<Entry> entries;
    for (const auto& e : fs::directory_iterator(dirPath, ec)) {
        if (e.path().filename().string().rfind(std::string(kind.prefix), 0) != 0) continue;
        std::error_code e2;
        const auto t = e.last_write_time(e2);
        if (e2) continue;
        if (e.path().extension() == kind.ext) {
            const auto size = e.file_size(e2);
            entries.push_back({t, e.path(), e2 ? 0 : size});
        } else if (e.path().filename().string().find(".tmp") != std::string::npos &&
                   fs::file_time_type::clock::now() - t > std::chrono::hours(1)) fs::remove(e.path(), e2);
    }
    // A successful write is newest by operation order, even when filesystem timestamps tie or the wall clock moves backward.
    std::ranges::sort(entries, [&path](const Entry& a, const Entry& b) {
        const bool aNew = a.path == path;
        const bool bNew = b.path == path;
        if (aNew || bNew) return aNew && !bNew;
        return a.time == b.time ? a.path > b.path : a.time > b.time;
    });
    size_t kept = 0;
    uint64_t keptBytes = 0;
    bool full = false;   // once one entry does not fit, every older one goes too: an older small file never outlives a newer big one
    for (const auto& entry : entries) {
        const bool fits = !full && kept < kind.maxFiles && (kind.budgetBytes == 0 || keptBytes + entry.size <= kind.budgetBytes);
        if (fits || entry.path == path) {
            ++kept;
            keptBytes += entry.size;
        } else {
            full = true;
            std::error_code removeEc;
            fs::remove(entry.path, removeEc);
            if (removeEc) {   // still on disk (a peer holds it): it still counts, so the next write rescans
                ++kept;
                keptBytes += entry.size;
            }
        }
    }
    {
        std::lock_guard lock(g_sweepMutex);
        g_knownEntries[tracker] = Known{kept, keptBytes};
    }
    return true;
}

}  // namespace mc2cache
