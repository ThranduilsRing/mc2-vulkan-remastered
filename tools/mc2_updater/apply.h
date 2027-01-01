// mc2_updater (1560): puts a downloaded update zip in place and can always go back. Header-only so tests/unit/test_update_apply.cpp runs the
// same code with a kill after every journal step. main.cpp adds the Windows parts (waiting for the game, the window, the restart).
//
// Contract shared with 1559 (the game) and 1561 (Linux and Mac): the working folder is <game>/.mc2-update/<version>/, the helper runs from a
// copy in there, it writes <game>/.mc2-update/state.txt (one word: ready, applying, done, rolledback, failed, then a reason line) and update.log.
//
// Putting in place: the zip is unpacked whole into <work>/new and checked (names, CRC, mc2.exe's version) before the game folder changes. A
// journal (<work>/journal.txt) holds the plan (with size and CRC of each file) and is flushed before each step. Each file that existed: the old
// one is kept under <work>/old by a hard link (a flushed copy where links are not possible), then ONE replacing rename puts the new one in (same
// drive, no copying), so no file is ever missing. mc2.exe goes last. A start with an unfinished journal goes on when every planned file is in
// place with the size and checksum the plan recorded, else it undoes, by what is really there and not by what is missing from new/.
#pragma once
#include "shipped_copies.h"
#include <zlib.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace mc2::updater {
namespace fs = std::filesystem;

inline fs::path fromUtf8(std::string_view s) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size())); }
inline std::string toUtf8(const fs::path& p) { const auto u = p.u8string(); return std::string(reinterpret_cast<const char*>(u.data()), u.size()); }

// "X.Y.Z" with numbers of up to 5 digits each, nothing else: the only form of a version that names a working folder.
inline std::optional<std::array<unsigned long, 3>> versionParts(std::string_view v) {
    std::array<unsigned long, 3> out{};
    std::size_t at = 0;
    for (std::size_t k = 0; k < 3; ++k) {
        std::size_t digits = 0;
        for (; at < v.size() && v[at] >= '0' && v[at] <= '9' && digits < 6; ++at, ++digits) out[k] = out[k] * 10 + static_cast<unsigned long>(v[at] - '0');
        if (digits == 0 || digits > 5 || (k < 2 ? (at >= v.size() || v[at++] != '.') : at != v.size())) return std::nullopt;
    }
    return out;
}

inline fs::path workRoot(const fs::path& game) { return game / ".mc2-update"; }
inline fs::path workFolder(const fs::path& game, std::string_view version) { return workRoot(game) / fromUtf8(version); }

// ---- state.txt and update.log ----

inline bool syncFile(const fs::path& path);

// false = state.txt is not on disk as written: the caller must not go on with "applying".
inline bool writeState(const fs::path& game, std::string_view word, std::string_view reason) {
    std::error_code ec;
    fs::create_directories(workRoot(game), ec);
    const auto tmp = workRoot(game) / "state.tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << word << "\n" << reason << "\n";
        if (!out) return false;
    }
    if (!syncFile(tmp)) return false;
    fs::rename(tmp, workRoot(game) / "state.txt", ec);
    return !ec;
}
inline void writeLog(const fs::path& game, std::string_view line) {
    std::ofstream out(workRoot(game) / "update.log", std::ios::binary | std::ios::app);
    out << line << "\n";
}

// ---- zip (no Zip64) ----

struct ZipEntry {
    std::string name;
    std::uint16_t madeBy = 0, flags = 0, method = 0;
    std::uint32_t crc = 0, packed = 0, size = 0, external = 0, offset = 0;
    bool dir() const { return !name.empty() && name.back() == '/'; }
    bool link() const {
        const bool unixLink = (madeBy >> 8) == 3 && ((external >> 16) & 0xF000) == 0xA000;
        return unixLink || (external & 0x400) != 0;   // a symbolic link, or a Windows reparse point
    }
};

inline std::uint16_t le16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
inline std::uint32_t le32(const unsigned char* p) { return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24); }

inline bool readZipDirectory(const fs::path& zip, std::vector<ZipEntry>& out, std::string& error) {
    std::ifstream in(zip, std::ios::binary | std::ios::ate);
    if (!in) { error = "the update zip cannot be read"; return false; }
    const auto size = static_cast<std::uint64_t>(in.tellg());
    const std::uint64_t tail = std::min<std::uint64_t>(size, 22 + 65535);
    std::vector<unsigned char> buf(static_cast<std::size_t>(tail));
    in.seekg(static_cast<std::streamoff>(size - tail));
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(tail));
    if (!in || tail < 22) { error = "the update zip is damaged"; return false; }
    std::size_t at = std::string::npos;
    for (std::size_t i = buf.size() - 22 + 1; i-- > 0;) if (le32(&buf[i]) == 0x06054b50) { at = i; break; }
    if (at == std::string::npos) { error = "the update zip is damaged"; return false; }
    const unsigned char* e = &buf[at];
    const std::uint16_t count = le16(e + 10);
    const std::uint32_t cdSize = le32(e + 12), cdOffset = le32(e + 16);
    if (le16(e + 4) != 0 || le16(e + 6) != 0 || count == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF) { error = "the update zip is a kind this helper cannot read"; return false; }
    if (static_cast<std::uint64_t>(cdOffset) + cdSize > size) { error = "the update zip is damaged"; return false; }
    std::vector<unsigned char> cd(cdSize);
    in.clear();
    in.seekg(cdOffset);
    in.read(reinterpret_cast<char*>(cd.data()), cdSize);
    if (!in) { error = "the update zip is damaged"; return false; }
    std::size_t p = 0;
    for (std::uint16_t k = 0; k < count; ++k) {
        if (p + 46 > cd.size() || le32(&cd[p]) != 0x02014b50) { error = "the update zip is damaged"; return false; }
        ZipEntry z;
        z.madeBy = le16(&cd[p + 4]);
        z.flags = le16(&cd[p + 8]);
        z.method = le16(&cd[p + 10]);
        z.crc = le32(&cd[p + 16]);
        z.packed = le32(&cd[p + 20]);
        z.size = le32(&cd[p + 24]);
        const std::uint16_t nameLen = le16(&cd[p + 28]), extraLen = le16(&cd[p + 30]), commentLen = le16(&cd[p + 32]);
        z.external = le32(&cd[p + 38]);
        z.offset = le32(&cd[p + 42]);
        if (p + 46 + nameLen + extraLen + commentLen > cd.size()) { error = "the update zip is damaged"; return false; }
        z.name.assign(reinterpret_cast<const char*>(&cd[p + 46]), nameLen);
        if (z.packed == 0xFFFFFFFF || z.size == 0xFFFFFFFF || z.offset == 0xFFFFFFFF) { error = "the update zip is a kind this helper cannot read"; return false; }
        out.push_back(std::move(z));
        p += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

inline std::string foldCase(std::string_view s) {
    std::string out(s);
    for (auto& c : out) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

// Empty = the names may be unpacked. Refused: absolute names, .., drive letters, links, two names equal without regard to case, a zip
// without mc2.exe, encrypted or unknown packing.
inline std::string checkNames(const std::vector<ZipEntry>& entries) {
    std::vector<std::string> seen;
    bool hasExe = false;
    for (const auto& z : entries) {
        const std::string_view n = z.name;
        if (n.empty()) return "the update zip has an empty name";
        if (n[0] == '/' || n[0] == '\\' || n.find('\\') != std::string_view::npos) return "the update zip has an absolute name: " + z.name;
        if (n.find(':') != std::string_view::npos) return "the update zip has a drive letter or stream name: " + z.name;
        if (std::any_of(n.begin(), n.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; })) return "the update zip has a name with control characters";
        const std::string_view body = z.dir() ? n.substr(0, n.size() - 1) : n;
        for (std::size_t pos = 0; pos <= body.size();) {
            const auto end = std::min(body.find('/', pos), body.size());
            const auto part = body.substr(pos, end - pos);
            if (part.empty() || part == "." || part == "..") return "the update zip has a name that leaves its folder: " + z.name;
            if (part.back() == '.' || part.back() == ' ') return "the update zip has a name Windows cannot hold: " + z.name;
            pos = end + 1;
        }
        if (z.link()) return "the update zip has a link: " + z.name;
        if (z.flags & 1) return "the update zip is encrypted";
        if (!z.dir() && z.method != 0 && z.method != 8) return "the update zip uses a packing this helper cannot read: " + z.name;
        const std::string key = foldCase(body);
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) return "the update zip has two names that differ only in case: " + z.name;
        seen.push_back(key);
        if (!z.dir() && key == "mc2.exe") hasExe = true;
    }
    if (!hasExe) return "the update zip has no mc2.exe";
    return {};
}

// Data of a finished file to the disk: a power cut after the journal says "new in place" must not leave an empty file there.
inline bool syncFile(const fs::path& path) {
#ifdef _WIN32
    std::FILE* f = _wfopen(path.c_str(), L"ab");
    if (!f) return false;
    const bool ok = std::fflush(f) == 0 && _commit(_fileno(f)) == 0;
#else
    std::FILE* f = std::fopen(path.c_str(), "ab");
    if (!f) return false;
    const bool ok = std::fflush(f) == 0 && fsync(fileno(f)) == 0;
#endif
    return std::fclose(f) == 0 && ok;
}

// A zip that reads back wrong and a disk that refuses the data are different answers: the player downloads the zip again only for the first.
inline const char* const kCannotWrite = "the disk is full or cannot be written: make room and choose UPDATE again";

// Streams one entry to `out`, checking size and CRC. failWrite (tests): true after the bytes written so far = the output fails there.
inline bool extractEntry(const fs::path& zip, const ZipEntry& z, const fs::path& out, std::string& error, const std::function<void(std::uint64_t)>& progress = {},
                         const std::function<bool(const std::string& name, std::uint64_t written)>& failWrite = {}) {
    std::ifstream in(zip, std::ios::binary);
    unsigned char local[30];
    in.seekg(z.offset);
    in.read(reinterpret_cast<char*>(local), 30);
    if (!in || le32(local) != 0x04034b50) { error = "the update zip is damaged at " + z.name; return false; }
    in.seekg(static_cast<std::streamoff>(z.offset) + 30 + le16(local + 26) + le16(local + 28));
    std::error_code ec;
    fs::create_directories(out.parent_path(), ec);
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    if (!file) { error = kCannotWrite; return false; }
    std::vector<unsigned char> inBuf(1 << 16), outBuf(1 << 16);
    std::uint32_t crc = crc32(0L, Z_NULL, 0);
    std::uint64_t left = z.packed, written = 0;
    z_stream s{};
    if (z.method == 8 && inflateInit2(&s, -MAX_WBITS) != Z_OK) { error = "out of memory"; return false; }
    bool ok = true, ended = z.method != 8, writeBad = false;
    const auto emit = [&](const unsigned char* p, std::size_t n) {
        crc = crc32(crc, p, static_cast<uInt>(n));
        written += n;
        file.write(reinterpret_cast<const char*>(p), static_cast<std::streamsize>(n));
        if (!file || (failWrite && failWrite(z.name, written))) writeBad = true;
        if (progress) progress(n);
    };
    while (ok && !writeBad && left > 0) {
        const auto take = static_cast<std::size_t>(std::min<std::uint64_t>(left, inBuf.size()));
        in.read(reinterpret_cast<char*>(inBuf.data()), static_cast<std::streamsize>(take));
        if (static_cast<std::size_t>(in.gcount()) != take) { ok = false; break; }
        left -= take;
        if (z.method == 0) { emit(inBuf.data(), take); continue; }
        s.next_in = inBuf.data();
        s.avail_in = static_cast<uInt>(take);
        while (!ended) {   // zlib may hold output after the input is used up: go on while the output buffer came back full
            s.next_out = outBuf.data();
            s.avail_out = static_cast<uInt>(outBuf.size());
            const int rc = inflate(&s, Z_NO_FLUSH);
            if (rc != Z_OK && rc != Z_STREAM_END && !(rc == Z_BUF_ERROR && s.avail_in == 0)) { ok = false; break; }
            emit(outBuf.data(), outBuf.size() - s.avail_out);
            if (writeBad) break;
            if (rc == Z_STREAM_END) ended = true;
            if (written > z.size) { ok = false; break; }
            if (s.avail_out != 0 && s.avail_in == 0) break;   // wants more input
        }
    }
    if (z.method == 8) inflateEnd(&s);
    file.close();
    if (writeBad) {   // the data was good up to the failed write: not the zip's fault
        fs::remove(out, ec);
        error = kCannotWrite;
        return false;
    }
    if (!ok || !ended || written != z.size || crc != z.crc) {
        fs::remove(out, ec);
        error = "the update zip is damaged at " + z.name + " (CRC or size)";
        return false;
    }
    if (!file || !syncFile(out)) {
        fs::remove(out, ec);
        error = kCannotWrite;
        return false;
    }
    return true;
}

// mc2.exe carries "MechCommander 2 Vulkan <version>" (gameosmain.cpp kReleaseName) followed by its terminating zero.
inline bool exeHasVersion(const fs::path& exe, std::string_view version) {
    const std::string needle = std::string("MechCommander 2 Vulkan ") + std::string(version) + std::string(1, '\0');
    std::ifstream in(exe, std::ios::binary);
    std::string carry;
    std::vector<char> chunk(1 << 20);
    while (in) {
        in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        std::string window = carry + std::string(chunk.data(), static_cast<std::size_t>(in.gcount()));
        if (window.find(needle) != std::string::npos) return true;
        carry = window.size() > needle.size() ? window.substr(window.size() - needle.size()) : window;
    }
    return false;
}

// ---- the plan and the journal ----

struct Step {
    std::string source;   // name in the zip (and under <work>/new)
    std::string target;   // name in the game folder: source, or source + ".new" for a factory setting the player changed
    bool hadOld = false;  // the game folder had `target` before
    bool hasSum = false;  // size and crc below are the plan's (an older journal has none: its end state cannot be proven)
    std::uint64_t size = 0;
    std::uint32_t crc = 0;
};

// Size and CRC-32 of a file: the new file is in place only when both are what the plan recorded.
inline bool matchesPlan(const fs::path& file, const Step& s) {
    std::error_code ec;
    if (!s.hasSum || fs::file_size(file, ec) != s.size || ec) return false;
    std::ifstream in(file, std::ios::binary);
    std::vector<char> buf(1 << 16);
    std::uint32_t crc = crc32(0L, Z_NULL, 0);
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        crc = crc32(crc, reinterpret_cast<const Bytef*>(buf.data()), static_cast<uInt>(in.gcount()));
    }
    return !in.bad() && crc == s.crc;
}

// 0 = the file is the one the plan recorded, 1 = read to the end and different, 2 = could not be read (a scanner, an error): says nothing.
inline int planState(const fs::path& file, const Step& s) {
    if (!s.hasSum) return 1;
    std::error_code ec;
    if (!fs::exists(file, ec) && !ec) return 1;   // gone (the player removed it): not ours any more
    const auto size = fs::file_size(file, ec);
    if (ec) return 2;
    std::ifstream in(file, std::ios::binary);
    if (!in.is_open()) return 2;
    std::vector<char> buf(1 << 16);
    std::uint32_t crc = crc32(0L, Z_NULL, 0);
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        crc = crc32(crc, reinterpret_cast<const Bytef*>(buf.data()), static_cast<uInt>(in.gcount()));
    }
    if (in.bad()) return 2;
    return size == s.size && crc == s.crc ? 0 : 1;
}

// Every planned file lies in the game folder with the size and checksum the plan recorded (shared by the normal end and the recovery).
inline bool planInPlace(const fs::path& game, const std::vector<Step>& plan) {
    for (const auto& s : plan)
        if (!matchesPlan(game / fromUtf8(s.target), s)) return false;
    return true;
}

// Same only when both were opened and read to the end: a file a scanner holds is not the same (an edit taken for ours would be replaced).
inline bool sameBytes(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    if (!x.is_open() || !y.is_open()) return false;
    std::vector<char> bx(1 << 16), by(1 << 16);
    while (x && y) {
        x.read(bx.data(), static_cast<std::streamsize>(bx.size()));
        y.read(by.data(), static_cast<std::streamsize>(by.size()));
        if (x.gcount() != y.gcount() || !std::equal(bx.begin(), bx.begin() + x.gcount(), by.begin())) return false;
    }
    return x.eof() && y.eof() && !x.bad() && !y.bad();
}

inline bool factorySetting(std::string_view name) {
    const auto n = foldCase(name);
    return n == "system.cfg" || n == "hiprefs.cfg" || n == "minprefs.cfg";
}

// A shipped mod file (mods/magic-*): the player edits these too, and they follow the same rule as the settings.
inline bool factoryFile(std::string_view name) {
    return factorySetting(name) || foldCase(name).rfind("mods/", 0) == 0;
}

// Our own pack of trees: nobody is meant to edit it, and a game unpacked by hand has no record, so it is replaced like any program file
// (the old one is still kept for the undo). Every other mod folder keeps the rule above.
inline bool ownPackFile(std::string_view name) { return foldCase(name).rfind("mods/remastered-trees/", 0) == 0; }

// The player changed a factory setting when theirs differs from ours and from the factory copy the last update recorded
// (<game>/.mc2-factory/<name>, the rule of scripts/unix/install.sh). Then theirs stays and ours goes beside it as <name>.new.
inline std::string targetFor(const fs::path& game, const fs::path& work, const std::string& source) {
    if (!factoryFile(source) || ownPackFile(source)) return source;
    std::error_code ec;
    const auto theirs = game / fromUtf8(source);
    if (!fs::exists(theirs, ec) || sameBytes(theirs, work / "new" / fromUtf8(source))) return source;
    const auto factory = game / ".mc2-factory" / fromUtf8(source);
    if (fs::exists(factory, ec) && sameBytes(factory, theirs)) return source;
    if (isShippedCopy(theirs, foldCase(source))) return source;   // an untouched copy an earlier release shipped: a game unpacked by hand has no record
    // Beside theirs, never over a file that is there: an earlier .new may hold the player's edit; only our own bytes are reused.
    const auto ours = work / "new" / fromUtf8(source);
    for (int n = 1;; ++n) {
        const std::string name = source + (n == 1 ? ".new" : ".new" + std::to_string(n));
        const auto beside = game / fromUtf8(name);
        if (!fs::exists(fs::symlink_status(beside, ec)) || sameBytes(beside, ours)) return name;
    }
}

// The player's own files (the list of install.sh and mc2_setup.py): a copy in the zip never replaces one that exists.
inline bool playerFile(std::string_view name) {
    const auto n = foldCase(name);
    const auto top = n.substr(0, n.find('/'));
    if (n.rfind("data/savegame", 0) == 0) return true;
    if (top == "options.cfg" || top == "orgprefs.cfg" || top == "mods.cfg" || top == "mods_active.cfg" || top == "imgui.ini" || top == "launcher_env.json" ||
        top == "saved_bookmarks" || top == "editor_recent.txt" || top == "savegame" || top == "saves" || top == "cache" || top == "crashes" || top == "logs" ||
        top == "debug_state" || top == "pipeline-warm")
        return true;
    return top.rfind("prefs", 0) == 0 && top.size() > 4 && top.compare(top.size() - 4, 4, ".cfg") == 0;
}

inline std::vector<Step> makePlan(const fs::path& game, const fs::path& work, const std::vector<ZipEntry>& entries) {
    std::vector<Step> plan;
    std::optional<Step> exe;
    std::error_code ec;
    for (const auto& z : entries) {
        if (z.dir()) continue;
        if (playerFile(z.name) && fs::exists(fs::symlink_status(game / fromUtf8(z.name), ec))) continue;   // theirs stays
        Step s{z.name, targetFor(game, work, z.name), false, true, z.size, z.crc};
        s.hadOld = fs::exists(fs::symlink_status(game / fromUtf8(s.target), ec));
        if (foldCase(z.name) == "mc2.exe") exe = s; else plan.push_back(s);
    }
    if (exe) plan.push_back(*exe);   // last
    return plan;
}

inline bool durableAppend(const fs::path& path, std::string_view line) {
#ifdef _WIN32
    std::FILE* f = _wfopen(path.c_str(), L"ab");
#else
    std::FILE* f = std::fopen(path.c_str(), "ab");
#endif
    if (!f) return false;
    bool ok = std::fwrite(line.data(), 1, line.size(), f) == line.size() && std::fputc('\n', f) != EOF && std::fflush(f) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(f)) == 0;
#else
    ok = ok && fsync(fileno(f)) == 0;
#endif
    return std::fclose(f) == 0 && ok;
}

struct Journal {
    std::string version;
    std::vector<Step> plan;
    bool begun = false, committed = false, undone = false, finished = false, undoing = false, records = false;
    std::vector<std::string> started;   // "step N <what>" lines: what the helper began (the rename itself may not have happened)
    bool unfinished() const { return begun && !committed && !undone; }   // a kill or a power cut stopped it: go on or undo
    bool undoCut() const { return undoing && !(undone && records); }   // an --undo began and did not end (files or records): the helper goes on with it, never the game's delete of old/
    bool began(const std::string& what) const { return std::find(started.begin(), started.end(), what) != started.end(); }
};
inline std::optional<Journal> readJournal(const fs::path& work) {
    std::ifstream in(work / "journal.txt", std::ios::binary);
    if (!in) return std::nullopt;
    Journal j;
    std::string line;
    if (!std::getline(in, line) || line != "mc2-update-journal 1") return std::nullopt;
    while (std::getline(in, line)) {
        if (line.rfind("version ", 0) == 0) j.version = line.substr(8);
        else if (line.rfind("plan\t", 0) == 0) {   // plan <hadOld> <target> <source> [<size> <crc>]
            std::vector<std::string> f;
            for (std::size_t at = 0, end = 0; end != std::string::npos; at = end + 1) {
                end = line.find('\t', at);
                f.push_back(line.substr(at, end == std::string::npos ? end : end - at));
            }
            if (f.size() != 4 && f.size() != 6) return std::nullopt;
            Step s{f[3], f[2], f[1] == "1", false, 0, 0};
            if (f.size() == 6) {
                char* e1 = nullptr; char* e2 = nullptr;
                s.size = std::strtoull(f[4].c_str(), &e1, 10);
                s.crc = static_cast<std::uint32_t>(std::strtoul(f[5].c_str(), &e2, 10));
                s.hasSum = !f[4].empty() && !f[5].empty() && *e1 == '\0' && *e2 == '\0';
            }
            j.plan.push_back(std::move(s));
        }
        else if (line.rfind("step ", 0) == 0) {
            const auto sp = line.find(' ', 5);
            if (sp != std::string::npos) j.started.push_back(line.substr(sp + 1));
        }
        else if (line == "begin") j.begun = true;
        else if (line == "commit") j.committed = true;
        else if (line == "undone") { j.undone = true; j.committed = false; }   // an undo that followed a commit that was not flushed wins
        else if (line == "finished") j.finished = true;
        else if (line == "undoing") j.undoing = true;
        else if (line == "records") j.records = true;
    }
    return j;
}

// No journal, or one shorter than its first line (a header cut off by a kill): nothing was planned, nothing moved.
inline bool journalAbsent(const fs::path& work) {
    std::error_code ec;
    const auto size = fs::file_size(work / "journal.txt", ec);
    return ec || size < std::string_view("mc2-update-journal 1\n").size();
}

// ---- moving files ----

struct Options {
    fs::path game, zip;
    std::string version;
    std::chrono::milliseconds retry{10000};       // a file held open by a scanner: try again this long
    bool resumed = false;                         // state.txt said "applying" before this run: an earlier helper was cut off
    std::function<bool(int step)> beforeStep;     // tests: false = the helper is killed here
    std::function<void(double part, const std::string& text)> progress;
    std::function<bool(const std::string& name, std::uint64_t written)> failWrite;   // tests: true = the output of the unpacking fails there
};

// A read-only file is replaced like any other: the attribute is cleared on the file that goes away (a kept copy is made first and keeps it).
#ifdef _WIN32
inline bool isReadOnly(const fs::path& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY) != 0;
}
inline void setReadOnly(const fs::path& p, bool on) {
    DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return;
    a = on ? (a | FILE_ATTRIBUTE_READONLY) : (a & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY));
    SetFileAttributesW(p.c_str(), a ? a : FILE_ATTRIBUTE_NORMAL);
}
#else
inline bool isReadOnly(const fs::path& p) {
    std::error_code ec;
    const auto st = fs::status(p, ec);
    return !ec && fs::is_regular_file(st) && (st.permissions() & fs::perms::owner_write) == fs::perms::none;
}
inline void setReadOnly(const fs::path& p, bool on) {
    std::error_code ec;
    fs::permissions(p, fs::perms::owner_write, on ? fs::perm_options::remove : fs::perm_options::add, ec);
}
#endif
inline void removeFile(const fs::path& p) {
    std::error_code ec;
    if (isReadOnly(p)) setReadOnly(p, false);
    fs::remove(p, ec);
}

inline bool moveFile(const fs::path& from, const fs::path& to, std::chrono::milliseconds retry) {
    const auto due = std::chrono::steady_clock::now() + retry;
    for (;;) {
        if (isReadOnly(to)) setReadOnly(to, false);
#ifdef _WIN32
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
#else
        std::error_code ec;
        fs::rename(from, to, ec);
        if (!ec) return true;
#endif
        if (std::chrono::steady_clock::now() >= due) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

enum class Result { Done, RolledBack, Failed, Killed };
struct Outcome {
    Result result = Result::Failed;
    std::string reason;
};

// Undo in reverse order; each file by what is on disk, so a second undo after a kill finds the same end.
inline bool undo(const Options& o, const Journal& j) {
    const fs::path work = workFolder(o.game, j.version);
    std::error_code ec;
    const auto written = readJournal(work);   // what the journal says was begun (j may be the plan held in memory)
    for (auto it = j.plan.rbegin(); it != j.plan.rend(); ++it) {
        const auto game = o.game / fromUtf8(it->target), fresh = work / "new" / fromUtf8(it->source), old = work / "old" / fromUtf8(it->target);
        // "Missing from new/" is not "installed" (a scanner removes files there). Installed = the new file is gone from new/ and what lies in
        // the game folder is the new file: by size and checksum of the plan, or (an older journal) by the journal having begun that rename.
        const bool placedLogged = written && (written->began("replace " + it->target) || written->began("new " + it->target));
        // A file that cannot be read (a scanner or a running program holds it) says nothing: no undo, no "undone", the next start tries again.
        const bool candidate = !fs::exists(fresh, ec) && fs::exists(game, ec);
        const int state = candidate && it->hasSum ? planState(game, *it) : 1;
        if (state == 2) {
            writeLog(o.game, "undo waits: " + it->target + " could not be read; the next start tries again");
            return false;
        }
        const bool placed = candidate && (it->hasSum ? state == 0 : placedLogged);
        if (!it->hadOld) {
            if (!placed) continue;   // nothing of ours there: whatever is in the game folder is not ours to touch
            fs::create_directories(fresh.parent_path(), ec);
            if (!moveFile(game, fresh, o.retry)) return false;
            continue;
        }
        if (!fs::exists(old, ec)) {
            // No kept copy. The new file in the game folder with no copy to give back is no undo (old exe, new data): stop, never "undone".
            if (placed) {
                writeLog(o.game, "undo stops: the kept copy of " + it->target + " is gone; the update cannot be undone");
                return false;
            }
            continue;   // otherwise the file in the game folder is never touched
        }
        if (placed) {
            if (!sameBytes(old, game) && !moveFile(old, game, o.retry)) return false;   // one replacing rename back
            // A kept copy equal to the file in place stays: a retry after a cut must still find it (the game removes old/ at the menu).
        } else if (!fs::exists(game, ec)) {
            if (!moveFile(old, game, o.retry)) return false;   // an older journal moved it away
        } else if (sameBytes(old, game)) {
            const bool readOnly = isReadOnly(old);   // only the kept link or copy
            removeFile(old);
            if (readOnly) setReadOnly(game, true);
        }
    }
    return durableAppend(work / "journal.txt", "undone");
}

// After commit: record the factory settings as shipped, remove the emptied new folder. `old` stays until the game reached its menu (1559).
// Once only (a "finished" line): a second run would record the player's later edits as the factory copy.
inline bool finish(const Options& o, const Journal& j) {
    const fs::path work = workFolder(o.game, j.version);
    std::error_code ec;
    if (j.finished) return true;
    for (const auto& s : j.plan) {
        if (!factoryFile(s.source)) continue;
        // A retry after a failed copy: the file must still be ours, never the player's edit made in between (the old record stays then).
        // A file that cannot be read says nothing (a scanner holds it): no record, no "finished", the next start tries again.
        const int state = planState(o.game / fromUtf8(s.target), s);
        if (state == 2) {
            writeLog(o.game, "the factory record of " + s.source + " waits: " + s.target + " could not be read; the next start tries again");
            return false;
        }
        if (state == 1) {
            writeLog(o.game, "the factory record of " + s.source + " is not taken: " + s.target + " is no longer the shipped file; the old record stays");
            continue;
        }
        // A copy that fails must not end as finished: the next update would take our untouched setting for one the player changed. The old record
        // stays (the copy goes to a temp name first); no "finished" line, so the next start tries again.
        const auto record = o.game / ".mc2-factory" / fromUtf8(s.source);
        // The record this one replaces is kept (or "none"), once, for --undo: it gives back exactly that, never a guess from the game folder.
        const auto kept = work / "records-before" / fromUtf8(s.source), none = work / "records-before" / fromUtf8(s.source + ".none");
        // Every question about a file has its own error code: a file that cannot be asked about (locked, forbidden) means "the next start tries again".
        std::error_code ke, ne;
        const bool haveKept = fs::exists(kept, ke), haveNone = fs::exists(none, ne);
        if (ke || ne) {
            writeLog(o.game, "the factory record of " + s.source + " waits: the kept copy could not be asked about; the next start tries again");
            return false;
        }
        if (!haveKept && !haveNone) {
            ec.clear();
            fs::create_directories(kept.parent_path(), ec);
            std::error_code qe;
            const bool haveRecord = !ec && fs::exists(record, qe);
            if (qe) ec = qe;
            if (!ec && haveRecord) fs::copy_file(record, kept, fs::copy_options::overwrite_existing, ec);
            else if (!ec) std::ofstream(none, std::ios::binary) << "none\n";
            bool nowKept = false;
            if (!ec) { nowKept = fs::exists(kept, qe); if (qe) ec = qe; }
            if (!ec && nowKept) setReadOnly(kept, false);   // the kept copy of a read-only record is only ours, and is flushed below
            if (!ec && !syncFile(nowKept ? kept : none)) ec = std::make_error_code(std::errc::io_error);   // flushed: a cut must not leave it empty
            if (!ec) {
                const bool k = fs::exists(kept, qe), n = fs::exists(none, ec);
                if (qe) ec = qe;
                else if (!ec && !k && !n) ec = std::make_error_code(std::errc::io_error);
            }
            if (ec) {
                fs::remove(kept, qe);
                fs::remove(none, qe);
                writeLog(o.game, "the factory record of " + s.source + " could not be kept for the undo; the next start tries again");
                return false;
            }
        }
        const auto temp = o.game / ".mc2-factory" / fromUtf8(s.source + ".tmp");
        ec.clear();
        fs::create_directories(record.parent_path(), ec);
        if (!ec) fs::copy_file(o.game / fromUtf8(s.target), temp, fs::copy_options::overwrite_existing, ec);
        const bool copied = !ec;
        if (copied && !moveFile(temp, record, o.retry)) ec = std::make_error_code(std::errc::permission_denied);   // read-only or held record
        if (ec) {
            const std::string why = ec.message();
            if (copied) fs::remove(temp, ec);
            writeLog(o.game, "the factory record of " + s.source + " could not be written (" + why + "); the old record stays, the next start tries again");
            return false;
        }
    }
    fs::remove_all(work / "new", ec);
    return durableAppend(work / "journal.txt", "finished");
}

inline Outcome runPlan(const Options& o, const Journal& j) {
    const fs::path work = workFolder(o.game, j.version), journal = work / "journal.txt";
    std::error_code ec;
    int step = 0;
    const auto rollBack = [&](const std::string& why) {
        writeLog(o.game, "undo: " + why);
        if (!undo(o, j)) return Outcome{Result::Failed, "could not undo after: " + why + "; the next start tries again"};
        return Outcome{Result::RolledBack, why};
    };
    // nullopt = go on; a kill (tests) stops here; a journal line that cannot be written (full disk) is an undo, never a stop with a half folder
    const auto next = [&](const std::string& what) -> std::optional<Outcome> {
        if (o.beforeStep && !o.beforeStep(step)) return Outcome{Result::Killed, {}};
        if (!durableAppend(journal, "step " + std::to_string(step) + " " + what)) return rollBack("the working folder cannot be written");
        ++step;
        return std::nullopt;
    };
    if (!durableAppend(journal, "begin")) return {Result::Failed, "the working folder cannot be written"};
    for (std::size_t i = 0; i < j.plan.size(); ++i) {
        const Step& s = j.plan[i];
        const auto game = o.game / fromUtf8(s.target), fresh = work / "new" / fromUtf8(s.source), old = work / "old" / fromUtf8(s.target);
        if (o.progress) o.progress(0.5 + 0.5 * static_cast<double>(i) / static_cast<double>(j.plan.size()), "Putting the new files in place");
        fs::create_directories(old.parent_path(), ec);
        fs::create_directories(game.parent_path(), ec);
        // Every file that existed is kept like mc2.exe: the old one stays in the game folder until ONE replacing rename puts the new one there,
        // so a stop never leaves a file missing. The keeper is a hard link, or a flushed copy (links impossible, or a read-only file: the
        // attribute is shared by links, and the copy must keep it).
        if (s.hadOld) {
            if (const auto stop = next("keep " + s.target)) return *stop;
            removeFile(old);
            const bool readOnly = isReadOnly(game);
            ec.clear();
            if (!readOnly) fs::create_hard_link(game, old, ec);
            if (readOnly || ec) {
                ec.clear();
                fs::copy_file(game, old, fs::copy_options::overwrite_existing, ec);
                if (!ec) {
                    setReadOnly(old, false);   // to flush it; the kept copy gets the game file's attribute back below
                    if (!syncFile(old)) ec = std::make_error_code(std::errc::io_error);
                    if (readOnly) setReadOnly(old, true);
                }
            }
            if (ec) return rollBack("the old " + s.target + " could not be kept");
        }
        if (const auto stop = next((s.hadOld ? "replace " : "new ") + s.target)) return *stop;
        if (!moveFile(fresh, game, o.retry)) return rollBack(s.target + (s.hadOld ? " is held by another program" : " could not be put in place"));
    }
    if (o.beforeStep && !o.beforeStep(step)) return {Result::Killed, {}};
    // A scanner may have taken a placed file (mc2.exe above all) since its rename: success only when the whole plan is really in place.
    if (!planInPlace(o.game, j.plan)) return rollBack("a new file went missing or changed before the update was complete");
    if (!durableAppend(journal, "commit")) return rollBack("the working folder cannot be written");
    if (!finish(o, j)) return {Result::Failed, "the factory settings could not be recorded; the next start tries again"};
    return {Result::Done, "updated to " + j.version};
}

// A start that finds a journal: finished, or goes on (mc2.exe already new), or undoes.
inline Outcome recover(const Options& o) {
    const fs::path work = workFolder(o.game, o.version);
    const auto j = readJournal(work);
    if (!j) return {Result::Failed, "the journal is damaged"};
    if (j->committed) return finish(o, *j) ? Outcome{Result::Done, "updated to " + j->version} : Outcome{Result::Failed, "the factory settings could not be recorded; the next start tries again"};
    if (j->undone) return {Result::RolledBack, "the update was stopped before it changed the game"};
    if (!j->begun) {   // cut off before the first step: close the journal so a later update of this version starts clean
        if (!durableAppend(work / "journal.txt", "undone")) return {Result::Failed, "the working folder cannot be written"};
        return {Result::RolledBack, "the update was stopped before it changed the game"};
    }
    // Goes on only when every planned file is really in place with the size and checksum the plan recorded; a journal without them
    // (older helper) or a file a scanner took away proves nothing: undo.
    if (!j->plan.empty() && planInPlace(o.game, j->plan)) {
        if (!durableAppend(work / "journal.txt", "commit")) {
            if (!undo(o, *j)) return {Result::Failed, "could not undo the stopped update; the next start tries again"};
            return {Result::RolledBack, "the working folder cannot be written"};
        }
        if (!finish(o, *j)) return {Result::Failed, "the factory settings could not be recorded; the next start tries again"};
        return {Result::Done, "updated to " + j->version};
    }
    if (!undo(o, *j)) return {Result::Failed, "could not undo the stopped update; the next start tries again"};
    return {Result::RolledBack, "the update was stopped and undone"};
}
// After an undo: the records finish() replaced come back, exactly as they were kept under <work>/records-before (or removed when there was none).
// Nothing is read from the game folder, so a player's edit is never taken for a factory copy. Repeating it gives the same end. A journal without
// the kept records (an older helper made it) leaves the records alone. False = a record could not be put back (a scanner): the undo is not over.
inline bool giveRecordsBack(const Options& o, const Journal& j) {
    const fs::path work = workFolder(o.game, j.version);
    std::error_code ec;
    for (const auto& s : j.plan) {
        if (!factoryFile(s.source)) continue;
        const auto record = o.game / ".mc2-factory" / fromUtf8(s.source), temp = o.game / ".mc2-factory" / fromUtf8(s.source + ".tmp");
        const auto kept = work / "records-before" / fromUtf8(s.source), none = work / "records-before" / fromUtf8(s.source + ".none");
        if (fs::exists(kept, ec)) {
            fs::create_directories(record.parent_path(), ec);
            ec.clear();
            fs::copy_file(kept, temp, fs::copy_options::overwrite_existing, ec);
            if (!ec && moveFile(temp, record, o.retry)) continue;
            fs::remove(temp, ec);
            return false;
        }
        if (fs::exists(none, ec)) removeFile(record);
    }
    return true;
}

// The first file that had an old copy, lies in the game as the new file, and has lost its kept copy (empty when none): such an undo would
// give new exe with old data, so it is refused before anything moves. Placed is judged as in undo().
// A file that cannot be read now says nothing, so it is refused too (it could turn out placed with no copy once the undo had begun).
inline std::string undoMissingCopy(const Options& o, const Journal& j) {
    const fs::path work = workFolder(o.game, j.version);
    std::error_code ec;
    const auto written = readJournal(work);
    for (const auto& s : j.plan) {
        if (!s.hadOld) continue;
        const auto game = o.game / fromUtf8(s.target), fresh = work / "new" / fromUtf8(s.source), old = work / "old" / fromUtf8(s.target);
        if (fs::exists(old, ec) || fs::exists(fresh, ec) || !fs::exists(game, ec)) continue;
        const bool placedLogged = written && (written->began("replace " + s.target) || written->began("new " + s.target));
        const int state = s.hasSum ? planState(game, s) : 1;
        if (state == 2) return s.target;
        const bool placed = s.hasSum ? state == 0 : placedLogged;
        if (placed) return s.target;
    }
    return {};
}

// An --undo that was refused before "undoing" changed nothing: the update keeps the state it had (done), so the undo can be tried again.
inline bool undoRefusedBeforeUndoing(const Journal& j) { return j.committed && j.finished && !j.undoing && !j.undone; }
// Every end of a refused --undo (the early checks of the helper and undoCommitted alike) goes through this: "failed" becomes "done".
inline bool undoKeepsDone(bool undo, const std::optional<Journal>& j, std::string_view word) {
    return undo && word == "failed" && j && undoRefusedBeforeUndoing(*j);
}

// `--undo`: puts the old files back after a finished update, while <work>/old is there (the game removes it at the next main menu).
// undo() works by what is on disk, so a second call after a cut goes on and a second call after the end changes nothing. The journal says
// "undoing" before anything moves and "records" at the very end: until then the helper is resumed (state stays applying), never ended as failed.
inline Outcome undoCommitted(const Options& o) {
    if (!versionParts(o.version)) return {Result::Failed, "the version is not of the form X.Y.Z"};
    const fs::path work = workFolder(o.game, o.version);
    std::error_code ec;
    const auto j = readJournal(work);
    if (!j) return {Result::Failed, "there is no update of " + o.version + " to undo"};
    const auto recordsDone = [&] {
        if (!giveRecordsBack(o, *j)) return Outcome{Result::Failed, "the factory records could not be put right; the next start tries again"};
        if (!durableAppend(work / "journal.txt", "records")) return Outcome{Result::Failed, "the working folder cannot be written"};
        return Outcome{Result::RolledBack, "the update of " + o.version + " was undone"};
    };
    if (j->undone) return j->undoing && !j->records ? recordsDone() : Outcome{Result::RolledBack, "the update of " + o.version + " was already undone"};
    if (!j->committed) return {Result::Failed, "the update of " + o.version + " is not finished: start the game, it finishes or undoes it"};
    if (!fs::is_directory(work / "old", ec)) return {Result::Failed, "the old files are gone: the new version reached its main menu"};
    if (!j->undoing) {   // before "undoing" is written; a resumed undo is stopped inside undo() where a copy is missing
        const auto lost = undoMissingCopy(o, *j);
        if (!lost.empty()) return {Result::Failed, "the old copy of " + lost + " is gone or the file cannot be read: the update cannot be undone, nothing was changed"};
    }
    if (!j->undoing && !durableAppend(work / "journal.txt", "undoing")) return {Result::Failed, "the working folder cannot be written"};
    if (!undo(o, *j)) return {Result::Failed, "could not undo the update; the next start tries again"};
    return recordsDone();
}

// Unpack and check the whole zip into <work>/new. Nothing in the game folder changes here.
inline Outcome unpack(const Options& o, std::vector<ZipEntry>& entries) {
    const fs::path work = workFolder(o.game, o.version);
    std::error_code ec;
    std::string error;
    if (!readZipDirectory(o.zip, entries, error)) return {Result::Failed, error};
    if (const auto why = checkNames(entries); !why.empty()) return {Result::Failed, why};
    fs::remove_all(work / "new", ec);
    if (fs::exists(work / "new", ec) || ec) return {Result::Failed, "an earlier unpacked update cannot be removed from the working folder"};
    std::uint64_t total = 0, done = 0;
    for (const auto& z : entries) total += z.size;
    for (const auto& z : entries) {
        if (z.dir()) continue;
        if (!extractEntry(o.zip, z, work / "new" / fromUtf8(z.name), error, [&](std::uint64_t n) {
                done += n;
                if (o.progress && total) o.progress(0.5 * static_cast<double>(done) / static_cast<double>(total), "Unpacking the update");
            }, o.failWrite))
            return {Result::Failed, error};
    }
    if (!exeHasVersion(work / "new" / "mc2.exe", o.version)) return {Result::Failed, "the mc2.exe in the update zip is not version " + o.version};
    return {Result::Done, {}};
}

// A game that starts while the helper's lock exists may go on only when state.txt holds an end word (the helper's own restart);
// "applying", any other word or none (unreadable) blocks it.
inline bool helperHasEnded(std::string_view word) { return word == "done" || word == "rolledback" || word == "failed"; }

// What a normal start does about an update: Block while a live helper has not ended (the editor start too: it loads the same files),
// Recover (look for a cut-off update) only for a game start with no helper, Go for the rest.
enum class StartAction { Go, Block, Recover };
inline StartAction startAction(bool editor, bool helperLive, std::string_view word) {
    if (helperLive) return helperHasEnded(word) ? StartAction::Go : StartAction::Block;
    return editor ? StartAction::Go : StartAction::Recover;
}

// True when state.txt says "applying" for exactly this version: an earlier helper of this update was cut off.
inline bool priorApplying(const fs::path& game, const std::string& version) {
    std::ifstream state(workRoot(game) / "state.txt", std::ios::binary);
    std::string word, reason;
    std::getline(state, word);
    std::getline(state, reason);
    for (std::string* s : {&word, &reason})
        while (!s->empty() && (s->back() == '\r' || s->back() == ' ')) s->pop_back();
    return word == "applying" && reason == "version " + version;
}

// The whole update: a journal from an earlier start is finished or undone first; a finished-and-undone one is started again.
inline Outcome apply(const Options& o) {
    if (!versionParts(o.version)) return {Result::Failed, "the version is not of the form X.Y.Z"};
    const fs::path work = workFolder(o.game, o.version);
    std::error_code ec;
    auto prior = readJournal(work);
    // A stopped --undo is finished first: old/ and the kept records are what it still needs, a fresh update must not drop them.
    if (prior && prior->undoCut()) {
        const auto u = undoCommitted(o);
        if (u.result != Result::RolledBack) return u;
        prior = readJournal(work);
    }
    if (prior) {
        // A finished journal kept in the folder (a done that was not cleaned, the game put back by hand) must not make this a no-op.
        // A journal without begin is a cut only for a resumed run; a fresh start drops it and begins again.
        if (!prior->finished && !prior->undone && (prior->committed || prior->begun || o.resumed)) return recover(o);
        fs::remove(work / "journal.txt", ec);
        fs::remove_all(work / "old", ec);
        fs::remove_all(work / "records-before", ec);
    } else if (o.resumed && journalAbsent(work)) {
        return {Result::RolledBack, "the update was stopped before it changed the game"};   // cut off before the journal header reached the disk
    }
    // The header goes first: a cut during the long unpacking leaves a journal without "begin", which the next start closes as stopped.
    fs::create_directories(work, ec);
    fs::remove(work / "journal.txt", ec);
    if (!durableAppend(work / "journal.txt", "mc2-update-journal 1\nversion " + o.version)) {
        fs::remove_all(work / "new", ec);   // an unpacked tree keeps a full disk full
        return {Result::Failed, kCannotWrite};
    }
    std::vector<ZipEntry> entries;
    if (auto u = unpack(o, entries); u.result != Result::Done) {
        fs::remove_all(work / "new", ec);   // best effort: failing to remove is no new error
        durableAppend(work / "journal.txt", "undone");   // not a cut: a refusal or a failure, nothing changed
        return u;
    }
    Journal j;
    j.version = o.version;
    j.plan = makePlan(o.game, work, entries);
    fs::remove_all(work / "old", ec);
    fs::remove_all(work / "records-before", ec);   // the kept records of an earlier run of this version are not this run's
    fs::create_directories(work / "old", ec);
    std::string text;
    for (const auto& s : j.plan)
        text += std::string(text.empty() ? "" : "\n") + "plan\t" + (s.hadOld ? "1" : "0") + "\t" + s.target + "\t" + s.source + "\t" + std::to_string(s.size) + "\t" + std::to_string(s.crc);
    if (!text.empty() && !durableAppend(work / "journal.txt", text)) {
        fs::remove_all(work / "new", ec);
        return {Result::Failed, kCannotWrite};
    }
    return runPlan(o, j);
}

// For the game (1559): state.txt says applying = an update was cut off (a kill, a power cut). The command to start the helper copy of the
// working folder again; it finishes or undoes and starts the game. Empty = nothing to do. The caller quits after starting it.
inline std::vector<std::string> resumeCommand(const fs::path& game, int gamePid) {
    std::ifstream state(workRoot(game) / "state.txt", std::ios::binary);
    std::string word, reason;
    if (!std::getline(state, word) || (word != "applying" && word != "applying\r")) return {};
    std::getline(state, reason);
    // Only the version state.txt names ("version X.Y.Z", written with every applying) and only while its journal is unfinished (cut off, or
    // committed but not recorded): a finished or undone folder of an earlier update is none of our business.
    while (!reason.empty() && (reason.back() == '\r' || reason.back() == ' ')) reason.pop_back();
    if (reason.rfind("version ", 0) != 0 || !versionParts(reason.substr(8))) return {};
    const std::string version = reason.substr(8);
    const fs::path work = workFolder(game, version);
    std::error_code ec;
    if (!fs::exists(work / "mc2_updater.exe", ec)) return {};
    const auto j = readJournal(work);
    if (!j && journalAbsent(work))   // cut off before the journal header reached the disk: the helper ends it as stopped
        return {toUtf8(work / "mc2_updater.exe"), "--game", toUtf8(game), "--zip", toUtf8(work / ("mc2-update-" + version + ".zip")),
                "--version", version, "--wait-pid", std::to_string(gamePid), "--restart"};
    if (j && j->undoCut())   // an --undo that was cut off or failed: it goes on (the zip is not needed)
        return {toUtf8(work / "mc2_updater.exe"), "--game", toUtf8(game), "--version", version, "--undo", "--wait-pid", std::to_string(gamePid), "--restart"};
    // A journal without "begin" (cut off while unpacked and planned, nothing moved) is resumed too: the helper closes it as stopped.
    if (!j || !(j->unfinished() || (j->committed && !j->finished) || (!j->begun && !j->undone && !j->finished))) return {};
    return {toUtf8(work / "mc2_updater.exe"), "--game", toUtf8(game), "--zip", toUtf8(work / ("mc2-update-" + version + ".zip")),
            "--version", version, "--wait-pid", std::to_string(gamePid), "--restart"};   // UTF-8, as the other strings of the contract
}

// At most one resume per start of the game and two failed ones in all: the game counts a try before it starts the helper, the helper clears the
// count when it ends with anything but "applying". The game says so once at the third start and then starts as usual.
constexpr int maxResumeTries = 2;
inline int resumeTries(const fs::path& game) {
    std::ifstream in(workRoot(game) / "resume-tries.txt", std::ios::binary);
    int n = 0;
    if (!(in >> n) || n < 0) return 0;
    return n;
}
inline bool noteResumeTry(const fs::path& game) {
    const int n = resumeTries(game) + 1;
    std::ofstream out(workRoot(game) / "resume-tries.txt", std::ios::binary | std::ios::trunc);
    out << n << "\n";
    return static_cast<bool>(out);
}
inline void clearResumeTries(const fs::path& game) {
    std::error_code ec;
    fs::remove(workRoot(game) / "resume-tries.txt", ec);
}

#ifdef _WIN32
// A name for a lock that belongs to one game folder: "Local\mc2-<kind>-<hash of the folder>".
inline std::wstring lockName(const wchar_t* kind, const fs::path& game) {
    std::uint64_t h = 1469598103934665603ull;
    std::string text = foldCase(toUtf8(game.lexically_normal()));
    std::replace(text.begin(), text.end(), '\\', '/');
    while (text.size() > 1 && text.back() == '/') text.pop_back();
    for (const unsigned char c : text) h = (h ^ c) * 1099511628211ull;
    wchar_t hex[17];
    swprintf(hex, 17, L"%016llx", static_cast<unsigned long long>(h));
    return std::wstring(L"Local\\mc2-") + kind + L"-" + hex;
}

// The restart after the update. False = Windows did not start mc2.exe (a scanner, a policy): the helper says so, never "starts again".
inline bool startGame(const fs::path& game) {
    std::wstring cmd = L"\"" + (game / "mc2.exe").wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW((game / "mc2.exe").c_str(), cmd.data(), nullptr, nullptr, FALSE, NORMAL_PRIORITY_CLASS, nullptr, game.c_str(), &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
#endif

}   // namespace mc2::updater
