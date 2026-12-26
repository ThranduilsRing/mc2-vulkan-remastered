// Stored tree shadow file reader (TSH3): header checks, zstd decode, expansion to the terrainSun buffer's words. Header-only so the unit test builds it.
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>
#include "../../3rdparty/basisu/zstd/zstd.h"

constexpr uint32_t kShareMagic = 0x33485354u, kShareVersion = 7, kShareBlocks = 128 * 128, kShareChunkCells = 1024 * 1024;
// Worker thread: read, check the header, zstd-decode, expand to the buffer's words [share bytes][heights][counter][table][pool]. Empty = unusable.
// File: 7 u32 {magic, version, chunks, key lo, key hi, slots, raw size}, zstd of per chunk x 16384 blocks of 8x8 coarse cells: {mode byte: bits 0-1 coarse
// (0 all lit, 1 all dark, 2 32 bytes of 4-bit values), bits 2-3 fine 16x16 cells (0 none, 1 lit, 2 dark, 3 64 bytes of 2-bit values)}, coarse data, fine data, height byte.
inline std::vector<uint32_t> readShare(const std::filesystem::path& path, uint32_t count, uint64_t key, uint64_t capSlots) {
    std::ifstream in(path, std::ios::binary);
    uint32_t h[7]{};
    in.read(reinterpret_cast<char*>(h), sizeof h);
    if (!in || h[0] != kShareMagic || h[1] != kShareVersion || h[2] != count || ((static_cast<uint64_t>(h[4]) << 32) | h[3]) != key || h[5] > capSlots || h[6] > (1u << 29)) return {};
    std::vector<uint8_t> packed((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), raw(h[6]);
    if (packed.empty() || ZSTD_decompress(raw.data(), raw.size(), packed.data(), packed.size()) != raw.size()) return {};
    const uint64_t coarseWords = count * (kShareChunkCells / 4ull), heightWords = count * (kShareBlocks / 4ull);
    std::vector<uint32_t> out(coarseWords + heightWords + 1 + count * kShareBlocks + h[5] * 64ull, 0u);
    uint32_t* heights = out.data() + coarseWords;
    uint32_t* table = heights + heightWords + 1;
    uint32_t* pool = table + count * kShareBlocks;
    heights[heightWords] = h[5];
    const uint8_t* p = raw.data();
    const uint8_t* const end = p + raw.size();
    auto put = [](uint32_t* w, uint32_t i, uint32_t v) { w[i >> 2] |= v << (8 * (i & 3)); };
    auto nib = [&](const uint8_t* q, uint32_t i, uint32_t mode) { return mode == 0 ? 255u : mode == 1 ? 0u : ((q[i >> 1] >> (4 * (i & 1))) & 15u) * 17u; };
    auto two = [&](const uint8_t* q, uint32_t i) { return ((q[i >> 2] >> (2 * (i & 3))) & 3u) * 85u; };
    uint32_t slots = 0;
    for (uint32_t c = 0; c < count; ++c)
        for (uint32_t b = 0; b < kShareBlocks; ++b) {
            if (p >= end) return {};
            const uint32_t mode = *p++, cm = mode & 3, fm = (mode >> 2) & 3, bx = b & 127, by = b >> 7;
            if (cm == 3 || (cm == 2 && end - p < 32)) return {};
            for (uint32_t i = 0; i < 64; ++i) put(out.data() + c * (kShareChunkCells / 4ull), (by * 8 + (i >> 3)) * 1024 + bx * 8 + (i & 7), nib(p, i, cm));
            if (cm == 2) p += 32;
            if (fm != 0) {
                if (slots >= h[5] || (fm == 3 && end - p < 64)) return {};
                table[c * kShareBlocks + b] = ++slots;
                for (uint32_t i = 0; i < 256; ++i) put(pool + (slots - 1) * 64ull, i, fm == 3 ? two(p, i) : fm == 1 ? 255u : 0u);
                if (fm == 3) p += 64;
            }
            if (p >= end) return {};
            heights[c * (kShareBlocks / 4) + (b >> 2)] |= static_cast<uint32_t>(*p++) << (8 * (b & 3));
        }
    return p == end && slots == h[5] ? out : std::vector<uint32_t>{};
}
