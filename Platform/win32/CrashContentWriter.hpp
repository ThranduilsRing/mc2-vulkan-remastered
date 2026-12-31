#pragma once
// Private leaf shared with the writer doctests. Opens retain paths; bundles resolve identities.
#include <windows.h>
#include <io.h>
#include <cstdint>
#include <cstdio>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace mc2::crash {
inline uint64_t hash(const void* data, size_t size, uint64_t h = 14695981039346656037ull) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
inline std::string quote(std::string_view s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c < 32) { char esc[7]; std::snprintf(esc, sizeof(esc), "\\u%04x", c); out += esc; }
        else out += static_cast<char>(c);
    }
    return out + '"';
}
class ContentWriter {
    HANDLE journal_ = INVALID_HANDLE_VALUE;
    char path_[MAX_PATH]{};
    std::mutex mutex_;
    std::unordered_set<std::string> seen_;
    struct OpenPath { std::string logical, owner; };
    std::vector<OpenPath> opened_;
    std::string profile_;   // user profile directory, replaced by %USERPROFILE% in recorded paths
    // Bundles get attached to reports: drop the \\?\ prefix and the user profile directory from recorded paths.
    std::string scrub(std::string_view p) const {
        if (p.starts_with("\\\\?\\")) p.remove_prefix(4);
        // The prefix must end on a path separator boundary: a profile of ...\Joe must not rewrite ...\Joel.
        if (!profile_.empty() && p.size() >= profile_.size() &&
            _strnicmp(p.data(), profile_.data(), profile_.size()) == 0 &&
            (p.size() == profile_.size() || p[profile_.size()] == static_cast<char>(92) || p[profile_.size()] == '/'))
            return "%USERPROFILE%" + std::string(p.substr(profile_.size()));
        return std::string(p);
    }
    void append(std::string_view line) {
        if (journal_ == INVALID_HANDLE_VALUE) return;
        DWORD wrote = 0;
        std::string record(line);
        record += '\n';
        WriteFile(journal_, record.data(), DWORD(record.size()), &wrote, nullptr);
    }
public:
    ~ContentWriter() {
        if (journal_ != INVALID_HANDLE_VALUE) {
            CloseHandle(journal_);
            DeleteFileA(path_);
        }
    }
    bool init(std::string_view path) {
        const std::string nul(path);
        if (nul.size() >= MAX_PATH) return false;   // no journal beats an invalid-parameter abort on a deep install path
        memcpy(path_, nul.c_str(), nul.size() + 1);
        char prof[MAX_PATH]{};
        const DWORD pl = GetEnvironmentVariableA("USERPROFILE", prof, MAX_PATH);
        if (pl && pl < MAX_PATH) profile_.assign(prof, pl);
        journal_ = CreateFileA(nul.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (journal_ == INVALID_HANDLE_VALUE) return false;
        append("{\"kind\":\"schema\",\"version\":1,\"hash_algorithm\":\"fnv1a64\",\"hashed_prefix_bytes\":65536,\"scope\":\"loaded File content; GPU shader identities in gpu_breadcrumbs.txt\"}");
        savePoint("none", "no save loaded or written this session");
        return true;
    }
    void mod(std::string_view id, int priority) {
        std::lock_guard lock(mutex_);
        append("{\"kind\":\"mod\",\"id\":" + quote(id) + ",\"priority\":" + std::to_string(priority) + "}");
    }
    void savePoint(std::string_view op, std::string_view path) {
        std::lock_guard lock(mutex_);
        append("{\"kind\":\"save_point\",\"operation\":" + quote(op) + ",\"path\":" + quote(scrub(path)) + "}");
    }
    // mtime is the file's FILETIME (100 ns ticks since 1601), 0 for an FST member.
    void identity(std::string_view name, std::string_view source, uint64_t h, uint64_t size, uint64_t mtime = 0) {
        append(std::format("{{\"kind\":\"content\",\"path\":{},\"source\":{},\"hash\":\"{:016x}\",\"bytes\":{},\"mtime\":{}}}",
                           quote(name), quote(source), h, size, mtime));
    }
    void image(std::string_view name, const void* data, size_t size) {
        const auto h = hash(data, size < 65536 ? size : 65536);   // the prefix the schema line names; outside the lock
        std::lock_guard lock(mutex_);
        const auto key = std::string(name) + ':' + std::to_string(h) + ':' + std::to_string(size);
        if (auto [it, fresh] = seen_.insert(key); fresh) identity(name, "fst-member", h, size);
    }
    // File::open records names only: no diagnostic handle queries, reads or journal writes.
    void fd(int, std::string_view logical, std::string_view owner) {
        if (journal_ == INVALID_HANDLE_VALUE) return;
        std::lock_guard lock(mutex_);
        const auto [it, fresh] = seen_.insert("path:" + std::string(logical));
        if (fresh) opened_.push_back({std::string(logical), std::string(owner)});
    }
    // Do not wait for a possibly faulting thread that owns the content mutex.
    bool snapshot(std::string_view folder) {
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) return false;
        // Prefix reads happen only when a bundle is requested. Paths may have changed
        // since open: these are bundle-time identities, never claimed as loaded bytes.
        for (const auto& path : opened_) {
            append("{\"kind\":\"opened_path\",\"path\":" + quote(scrub(path.logical)) +
                   ",\"source\":" + quote(path.owner) + "}");
            HANDLE file = CreateFileA(path.logical.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) continue;
            BY_HANDLE_FILE_INFORMATION info{};
            static char bytes[65536]; DWORD got = 0; // protected by mutex_; never consume the crash stack reserve
            if (GetFileInformationByHandle(file, &info) && ReadFile(file, bytes, sizeof(bytes), &got, nullptr))
                identity(scrub(path.logical), "bundle-time-prefix", hash(bytes, got),
                    (static_cast<uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                    (static_cast<uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime);
            CloseHandle(file);
        }
        char dst[MAX_PATH];
        const auto r = std::format_to_n(dst, MAX_PATH - 1, "{}\\content.jsonl", folder);
        if (r.size >= MAX_PATH) return false;
        *r.out = '\0';
        return CopyFileA(path_, dst, FALSE) != FALSE;
    }
};
}
