// bcenc: max-quality BC7 / BC5 block encoder for the texture recook (tools/assets/bc_cook.py).
//
// WHAT: reads one raw RGBA8 mip chain, writes the BC blocks of every level, concatenated. Deterministic: the same input bytes
// and the same build give the same output bytes (single thread, no randomness; the caller parallelises over files).
// WHY: the recook ships BC7 / BC5 only where it matches the lossless source; bc7e "slowest" is the highest-quality BC7
// profile of bc7enc_rdo and rgbcx HQ is its BC5 counterpart.
//
// Input file : "BCE1", u32 mode (7 = BC7, 5 = BC5), u32 levels, then per level u32 w, u32 h, w*h*4 RGBA8 bytes (mip 0 first).
// Output file: per level ((w+3)/4)*((h+3)/4) blocks of 16 bytes. Edge texels pad partial blocks by replication.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <algorithm>
#include "bc7e_ispc.h"
#include "rgbcx.h"

static bool readAll(const char* path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out.resize(static_cast<size_t>(n));
    const bool ok = std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

static uint32_t rd32(const std::vector<uint8_t>& b, size_t at) {
    uint32_t v;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

int main(int argc, char** argv) {
    if (argc != 3) { std::fprintf(stderr, "usage: bcenc in.raw out.bin\n"); return 2; }
    std::vector<uint8_t> in;
    if (!readAll(argv[1], in) || in.size() < 12 || std::memcmp(in.data(), "BCE1", 4) != 0) { std::fprintf(stderr, "bad input\n"); return 2; }
    const uint32_t mode = rd32(in, 4), levels = rd32(in, 8);
    if ((mode != 7 && mode != 5) || levels == 0 || levels > 16) { std::fprintf(stderr, "bad header\n"); return 2; }

    ispc::bc7e_compress_block_init();
    rgbcx::init();
    ispc::bc7e_compress_block_params params;
    ispc::bc7e_compress_block_params_init_slowest(&params, false);

    FILE* out = std::fopen(argv[2], "wb");
    if (!out) return 3;
    size_t at = 12;
    for (uint32_t lv = 0; lv < levels; ++lv) {
        if (at + 8 > in.size()) { std::fclose(out); return 2; }
        const uint32_t w = rd32(in, at), h = rd32(in, at + 4);
        at += 8;
        if (!w || !h || at + static_cast<size_t>(w) * h * 4 > in.size()) { std::fclose(out); return 2; }
        const uint8_t* px = in.data() + at;
        at += static_cast<size_t>(w) * h * 4;
        const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
        std::vector<uint8_t> tiles(static_cast<size_t>(bw) * bh * 64);   // block-major: 16 RGBA texels per block
        for (uint32_t by = 0; by < bh; ++by)
            for (uint32_t bx = 0; bx < bw; ++bx) {
                uint8_t* t = tiles.data() + (static_cast<size_t>(by) * bw + bx) * 64;
                for (uint32_t y = 0; y < 4; ++y)
                    for (uint32_t x = 0; x < 4; ++x)
                        std::memcpy(t + (y * 4 + x) * 4, px + (static_cast<size_t>(std::min(by * 4 + y, h - 1)) * w + std::min(bx * 4 + x, w - 1)) * 4, 4);
            }
        std::vector<uint8_t> blocks(static_cast<size_t>(bw) * bh * 16);
        if (mode == 7) {
            ispc::bc7e_compress_blocks(bw * bh, reinterpret_cast<uint64_t*>(blocks.data()), reinterpret_cast<const uint32_t*>(tiles.data()), &params);
        } else {
            for (size_t b = 0; b < static_cast<size_t>(bw) * bh; ++b)
                rgbcx::encode_bc5_hq(blocks.data() + b * 16, tiles.data() + b * 64, 0, 1, 4);
        }
        std::fwrite(blocks.data(), 1, blocks.size(), out);
    }
    return std::fclose(out) == 0 ? 0 : 3;
}
