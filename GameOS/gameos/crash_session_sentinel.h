#pragma once
// Session sentinel: a file the game writes when its frame loop starts and deletes when the loop ends or a crash bundle is written.
// A sentinel left behind by a process that is gone means the session died with no handler running (external kill, a stack overflow
// that faulted inside the filter, a fast-fail): the next launch turns it into a crash record, so no exit is silent.
#include <atomic>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace mc2::crash {

struct SessionSentinel {
    uint32_t pid = 0;
    uint64_t created = 0;   // process creation time (FILETIME ticks): a reused pid has a different one
    std::string build;
};

inline std::string formatSentinel(const SessionSentinel& s) {
    return "pid=" + std::to_string(s.pid) + "\ncreated=" + std::to_string(s.created) + "\nbuild=" + s.build + "\n";
}

inline std::optional<SessionSentinel> parseSentinel(std::string_view text) {
    SessionSentinel s;
    bool havePid = false, haveCreated = false;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "pid") havePid = std::from_chars(value.data(), value.data() + value.size(), s.pid).ec == std::errc{};
        else if (key == "created") haveCreated = std::from_chars(value.data(), value.data() + value.size(), s.created).ec == std::errc{};
        else if (key == "build") s.build = std::string(value);
    }
    if (!havePid || !haveCreated || s.pid == 0) return std::nullopt;
    return s;
}

// The sentinel's session is over when its pid is gone or now names a different process.
inline bool sentinelOrphaned(const SessionSentinel& s, bool pidAlive, uint64_t liveCreated) {
    return !pidAlive || liveCreated != s.created;
}

// Retire an orphan only after its record is durable, or the harness marked this exact session before stopping it.
template <typename WriteRecord>
bool retireOrphanedSentinel(const SessionSentinel& s, const std::optional<SessionSentinel>& stopped, WriteRecord writeRecord) {
    if (stopped && s.created != 0 && stopped->pid == s.pid && stopped->created == s.created) return true;
    return writeRecord();
}

// The last Vulkan state a session wrote (present result, last allocation failure, device-lost flag); empty fields read "none".
struct VkLastState {
    std::string present, alloc, device;
};

inline std::string formatVkState(const VkLastState& v) {
    auto f = [](std::string_view s) { return s.empty() ? std::string("none") : std::string(s); };
    return "present=" + f(v.present) + "\nalloc=" + f(v.alloc) + "\ndevice=" + f(v.device) + "\n";
}

// Replace one field by key; an unknown key changes nothing. True when the stored value changed (the caller flushes only then).
inline bool setVkState(VkLastState& v, std::string_view key, std::string_view value) {
    std::string* field = key == "present" ? &v.present : key == "alloc" ? &v.alloc : key == "device" ? &v.device : nullptr;
    if (!field || *field == value) return false;
    field->assign(value);
    return true;
}

// What a report must say about the PC: Windows, the graphics card with its driver, Wine/Proton, the mounted mods. Empty fields are left out.
struct SystemNotes {
    std::string windows, card, wine, mods;
};

inline bool setSystemNote(SystemNotes& s, std::string_view key, std::string_view value) {
    std::string* field = key == "windows" ? &s.windows : key == "card" ? &s.card : key == "wine" ? &s.wine : key == "mods" ? &s.mods : nullptr;
    if (!field || *field == value) return false;
    field->assign(value);
    return true;
}

inline std::string formatSystemNotes(const SystemNotes& s) {
    std::string out;
    const auto line = [&](std::string_view name, std::string_view v) { if (!v.empty()) out += std::string(name) + "=" + std::string(v) + "\n"; };
    line("windows", s.windows);
    line("card", s.card);
    line("wine", s.wine);
    line("mods", s.mods);
    return out;
}

// Ends the .vk record when the session is over. The crash filter must neither wait on a lock a faulting thread may hold nor allocate:
// on that path (mayBlock=false) the closed flag is set without the lock and the file is removed whether or not the lock was won.
template <typename RemoveFile>
void closeVkRecord(std::mutex& m, std::atomic<bool>& closed, bool mayBlock, RemoveFile removeFile) {
    std::unique_lock<std::mutex> lock(m, std::defer_lock);
    if (mayBlock) lock.lock(); else lock.try_lock();
    closed.store(true);
    removeFile();
}

// The battle file of a session: its name below the user folder, bound to the profile it was made under. Only the generated
// basename is taken, so a note can never point outside <user folder>/replays.
inline bool battleNoteValid(std::string_view note) {
    constexpr std::string_view head = "replays/battle-", tail = ".mc2replay";
    if (note.size() <= head.size() + tail.size() || note.size() > 64 || !note.starts_with(head) || !note.ends_with(tail)) return false;
    for (char c : note.substr(head.size(), note.size() - head.size() - tail.size()))
        if (c < '0' || c > '9') return false;
    return true;
}

inline uint64_t profileTag(std::string_view root) {
    uint64_t h = 14695981039346656037ull;   // FNV-1a, case-folded: a drive letter's case is not another profile
    for (unsigned char c : root) h = (h ^ (c >= 'A' && c <= 'Z' ? c + 32 : c)) * 1099511628211ull;
    return h;
}

struct BattleNote {
    std::string name;   // empty: no battle file
    uint64_t profile = 0;
};

inline std::string formatBattleNote(const BattleNote& b) {
    if (b.name.empty()) return {};
    return "battle_file=" + b.name + "\nbattle_profile=" + std::to_string(b.profile) + "\n";
}

inline BattleNote parseBattleNote(std::string_view text) {
    BattleNote b;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.starts_with("battle_file=")) b.name = std::string(line.substr(12));
        else if (line.starts_with("battle_profile=")) std::from_chars(line.data() + 15, line.data() + line.size(), b.profile);
    }
    if (!battleNoteValid(b.name)) return {};
    return b;
}

// The .vk text as crash.txt may show it: the battle note holds a hash of the user folder's path (the Windows account name), which
// the report a player posts must not carry.
inline std::string reportedVkState(std::string_view text) {
    std::string out;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        const std::string_view line = text.substr(0, nl == std::string_view::npos ? text.size() : nl + 1);
        text.remove_prefix(line.size());
        if (!line.starts_with("battle_file=") && !line.starts_with("battle_profile=")) out += line;
    }
    return out;
}

// The step of the last whole checkpoint row ("H <step> ...") in a tail of the file; -1 when there is none. A row without its
// line end is a write the crash cut off. No allocation: the crash filter calls it.
inline int64_t lastCheckpointStep(std::string_view tail) {
    int64_t found = -1;
    while (true) {
        const size_t nl = tail.find('\n');
        if (nl == std::string_view::npos) return found;
        const std::string_view line = tail.substr(0, nl);
        tail.remove_prefix(nl + 1);
        int64_t step = 0;
        if (line.starts_with("H ") && std::from_chars(line.data() + 2, line.data() + line.size(), step).ec == std::errc{}) found = step;
    }
}

// Copies <root>/<note> to dest (the next-start path; the crash filter has its own loop). "copied", "too large" or "none".
// No copy for a note outside replays/, a link, or a file that grows past the limit while it is read; a partial dest is removed.
inline std::string_view copyBattleFile(const std::filesystem::path& root, std::string_view note,
                                       const std::filesystem::path& dest, uint64_t limit) {
    if (!battleNoteValid(note)) return "none";
    std::error_code ec;
    const auto dir = root / "replays";
    const auto src = dir / std::string(note.substr(8));
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(dir, ec)) || ec) return "none";
    const auto status = std::filesystem::symlink_status(src, ec);
    if (ec || status.type() != std::filesystem::file_type::regular) return "none";
    const auto size = std::filesystem::file_size(src, ec);
    if (ec) return "none";
    if (size > limit) return "too large";
    std::ifstream in(src, std::ios::binary);   // path-audit: loose-only (the player's own replay folder)
    std::ofstream out(dest, std::ios::binary | std::ios::trunc);
    if (!in || !out) { out.close(); std::filesystem::remove(dest, ec); return "none"; }
    char buf[16384];
    uint64_t total = 0;
    bool tooLarge = false;
    while (in.read(buf, sizeof buf) || in.gcount() > 0) {
        total += static_cast<uint64_t>(in.gcount());
        if (total > limit) { tooLarge = true; break; }
        out.write(buf, in.gcount());
    }
    out.close();
    if (tooLarge || !out || in.bad()) {
        std::filesystem::remove(dest, ec);
        return tooLarge ? "too large" : "none";
    }
    return "copied";
}

}  // namespace mc2::crash
