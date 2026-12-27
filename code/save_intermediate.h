#pragma once
// A save packet built from a scratch file (.fti, .abl, logistics FIT): write it, close it, read it back whole, delete it.
// Any failure on the way returns nullopt so the caller fails the save instead of packing a short or empty buffer.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include "../mclib/file.h"

namespace mc2 {

// Test seams; null = production behaviour. allocOk(n) false (or a throw) = the n-byte buffer could not be had; read replaces File::read.
struct IntermediateHooks {
    std::function<bool(std::size_t)> allocOk;
    std::function<long(File&, unsigned char*, long)> read;
    std::function<long(File&, const char*)> open;
    std::function<long(File&, const unsigned char*, long)> write;   // replaces File::write (writeLoadScratch)
};

// create() opens the scratch file and returns true on success; fill() writes it; closeOk() closes it and returns true when every
// write and the close took (check writeFailed AFTER close: the footer is written by close).
template <class Create, class Fill, class CloseOk>
std::optional<std::vector<std::uint8_t>> writeIntermediate(std::string_view pathView, Create&& create, Fill&& fill, CloseOk&& closeOk,
    const IntermediateHooks& hooks = {})
{
    const std::string path(pathView);
    struct Scratch {
        const std::string& path;
        ~Scratch() { std::error_code ec; std::filesystem::remove(path, ec); }
    } scratch{path};
    bool closed = false;
    try {
        if (!create()) { closed = true; closeOk(); return std::nullopt; }   // release a half-open handle so the scratch can be deleted (Windows)
        fill();
        closed = true;
        if (!closeOk()) return std::nullopt;
        File in;
        if ((hooks.open ? hooks.open(in, path.c_str()) : in.open(path.c_str(), READ, 50, true)) != NO_ERR) return std::nullopt;
        const unsigned long size = in.fileSize();
        if (size == 0) { in.close(); return std::nullopt; }
        if (hooks.allocOk && !hooks.allocOk(size)) { in.close(); return std::nullopt; }
        std::vector<std::uint8_t> bytes(size);
        const long got = hooks.read ? hooks.read(in, bytes.data(), static_cast<long>(size))
                                    : in.read(bytes.data(), static_cast<long>(size));
        in.close();
        if (got != static_cast<long>(size)) return std::nullopt;
        return bytes;
    } catch (...) {
        if (!closed) { try { closeOk(); } catch (...) {} }
        return std::nullopt;
    }
}

// A load's packet, read whole: nullopt when it is missing, empty, larger than maxBytes or read short. Packets is PacketFile or a fake.
template <class Packets>
std::optional<std::vector<std::uint8_t>> readWholePacket(Packets& file, long packet, std::size_t maxBytes)
{
    if (packet < 0 || file.seekPacket(static_cast<int>(packet)) != NO_ERR) return std::nullopt;
    const long size = file.getPacketSize();
    if (size <= 0 || static_cast<std::size_t>(size) > maxBytes) return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (file.readPacket(static_cast<int>(packet), bytes.data()) != size) return std::nullopt;
    return bytes;
}

// The save directory is a native path. ABL's normal script lookup folds archive
// names to lower case, which can select another directory on a case-sensitive disk.
inline std::unique_ptr<File> openScriptScratch(const char* path)
{
    auto file = std::make_unique<File>();
    if (file->open(path, READ, 50, true) != NO_ERR) return {};
    return file;
}

// A load scratch file for a reader that takes a file name (ABL): written whole, closed, and read back the same. Any short or
// failed step removes the file and returns false, so the caller refuses the load before the running mission is torn down.
inline bool writeLoadScratch(std::string_view pathView, std::span<const std::uint8_t> bytes, const IntermediateHooks& hooks = {})
{
    const std::string path(pathView);
    auto removeScratch = [&] { std::error_code ec; std::filesystem::remove(path, ec); };
    if (bytes.empty()) return false;
    const long size = static_cast<long>(bytes.size());
    bool ok = false;
    try {
        File out;
        if (out.open(path.c_str(), CREATE, 50, true) != NO_ERR) { removeScratch(); return false; }
        const long wrote = hooks.write ? hooks.write(out, bytes.data(), size)
                                       : out.write(const_cast<unsigned char*>(bytes.data()), bytes.size());
        out.close();
        if (wrote == size && !out.writeFailed()) {
            File in;
            if ((hooks.open ? hooks.open(in, path.c_str()) : in.open(path.c_str(), READ, 50, true)) == NO_ERR) {
                if (in.fileSize() == static_cast<unsigned long>(size)) {
                    std::vector<std::uint8_t> back(bytes.size());
                    const long got = hooks.read ? hooks.read(in, back.data(), size) : in.read(back.data(), size);
                    ok = got == size && std::equal(back.begin(), back.end(), bytes.begin());
                }
                in.close();
            }
        }
    } catch (...) {
        ok = false;
    }
    if (!ok) removeScratch();
    return ok;
}

// The logistics (campaign) packet of a v1 save: two before the last END packet (a v1 file may carry a legacy R2 packet after END).
// A v2 save has it three before its section container. nullopt when there is no END packet.
template <class Packets>
std::optional<long> savedLogisticsPacket(Packets& file)
{
    for (long p = static_cast<long>(file.getNumPackets()) - 1; p >= 2; --p) {
        if (file.seekPacket(static_cast<int>(p)) != NO_ERR || file.getPacketSize() != 4) continue;
        unsigned char end[4]{};
        if (file.readPacket(static_cast<int>(p), end) == 4 && std::memcmp(end, "END", 4) == 0) return p - 2;
    }
    return std::nullopt;
}

struct LoadPackets { long mission; long script; long logistics; };

// The text packets Mission::load reads after teardown, read and checked before it.
struct StagedLoad {
    std::vector<std::uint8_t> mission;     // parsed in memory
    std::vector<std::uint8_t> logistics;   // parsed in memory
};

// Read the mission, script and logistics packets whole and write the script to scriptScratch (its reader takes a file name).
// nullopt, with no scratch file left, when any packet is missing, empty or short, or the scratch is not written and read back whole.
template <class Packets>
std::optional<StagedLoad> stageLoadPackets(Packets& file, LoadPackets packets, std::string_view scriptScratch, std::size_t maxBytes,
    const IntermediateHooks& hooks = {})
{
    auto mission = readWholePacket(file, packets.mission, maxBytes);
    auto script = readWholePacket(file, packets.script, maxBytes);
    auto logistics = readWholePacket(file, packets.logistics, maxBytes);
    if (!mission || !script || !logistics || !writeLoadScratch(scriptScratch, *script, hooks)) return std::nullopt;
    return StagedLoad{std::move(*mission), std::move(*logistics)};
}

// Mission::load's order: stage() reads and checks every packet the load needs as text; only then is the running mission torn
// down. A failed stage tears nothing down and runs refuse() (remove the scratch files, show the refusal); returns whether it tore down.
template <class Stage, class Teardown, class Refuse>
bool stageBeforeTeardown(Stage&& stage, Teardown&& teardown, Refuse&& refuse)
{
    if (!stage()) { refuse(); return false; }
    teardown();
    return true;
}

} // namespace mc2
