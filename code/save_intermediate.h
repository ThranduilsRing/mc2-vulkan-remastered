#pragma once
// A save packet built from a scratch file (.fti, .abl, logistics FIT): write it, close it, read it back whole, delete it.
// Any failure on the way returns nullopt so the caller fails the save instead of packing a short or empty buffer.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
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
        if ((hooks.open ? hooks.open(in, path.c_str()) : in.open(path.c_str())) != NO_ERR) return std::nullopt;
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

} // namespace mc2
