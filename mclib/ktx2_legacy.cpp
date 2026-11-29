// Lossless packed textures (tools/assets/pack_assets.py) are stored as "<name>.tga.ktx2" / ".png.ktx2" / ".jpg.ktx2"; the VFS serves
// them at the original's key and rung. Legacy readers (UI sheets, terrain masks, mission previews, TGA header probes) keep parsing
// TGA / PNG bytes, so the bytes are rebuilt here from mip 0 with the original's channel count and row order.
#include "vfs.h"
#include "../RenderCore/KtxLoader.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace mc2::vfs {
namespace {
uint32_t u32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
void put16(std::vector<uint8_t>& o, uint32_t v) { o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8)); }
void put32be(std::vector<uint8_t>& o, uint32_t v) { for (int s = 24; s >= 0; s -= 8) o.push_back(uint8_t(v >> s)); }

uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0) {
    static uint32_t t[256];
    static bool init = [] { for (uint32_t i = 0; i < 256; ++i) { uint32_t v = i; for (int k = 0; k < 8; ++k) v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1; t[i] = v; } return true; }();
    (void)init;
    c = ~c;
    while (n--) c = t[(c ^ *p++) & 0xff] ^ (c >> 8);
    return ~c;
}

void chunk(std::vector<uint8_t>& o, const char* type, const std::vector<uint8_t>& data) {
    put32be(o, static_cast<uint32_t>(data.size()));
    const size_t at = o.size();
    o.insert(o.end(), type, type + 4);
    o.insert(o.end(), data.begin(), data.end());
    put32be(o, crc32(o.data() + at, o.size() - at));
}

// PNG, 8-bit, stored (uncompressed) deflate blocks: the pixels are what matters, readers inflate it like any other PNG.
std::vector<uint8_t> encodePng(const uint8_t* rgba, uint32_t w, uint32_t h, int channels) {
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(h) * (1 + static_cast<size_t>(w) * channels));
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* s = rgba + (static_cast<size_t>(y) * w + x) * 4;
            raw.insert(raw.end(), s, s + channels);
        }
    }
    std::vector<uint8_t> z{0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw.size(); i += 5552) {
        const size_t n = std::min<size_t>(5552, raw.size() - i);
        for (size_t k = 0; k < n; ++k) { a += raw[i + k]; b += a; }
        a %= 65521; b %= 65521;
    }
    for (size_t i = 0; i < raw.size(); i += 65535) {
        const size_t n = std::min<size_t>(65535, raw.size() - i);
        z.push_back(i + n >= raw.size() ? 1 : 0);
        put16(z, static_cast<uint32_t>(n)); put16(z, static_cast<uint32_t>(~n & 0xffff));
        z.insert(z.end(), raw.begin() + i, raw.begin() + i + n);
    }
    put32be(z, (b << 16) | a);
    std::vector<uint8_t> out{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    std::vector<uint8_t> ihdr;
    put32be(ihdr, w); put32be(ihdr, h);
    ihdr.insert(ihdr.end(), {8, static_cast<uint8_t>(channels == 4 ? 6 : 2), 0, 0, 0});
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

std::vector<uint8_t> encodeTga(const uint8_t* rgba, uint32_t w, uint32_t h, int bpp, uint8_t desc) {
    std::vector<uint8_t> o(18, 0);
    o[2] = bpp == 8 ? 3 : 2;   // 8-bit grayscale masks are stored with R = G = B
    o[12] =uint8_t(w); o[13] = uint8_t(w >> 8); o[14] = uint8_t(h); o[15] = uint8_t(h >> 8); o[16] = uint8_t(bpp); o[17] = desc;
    const int bytes = bpp / 8;
    o.reserve(18 + static_cast<size_t>(w) * h * bytes);
    const bool topDown = (desc & 0x20) != 0;
    for (uint32_t row = 0; row < h; ++row) {
        const uint32_t y = topDown ? row : h - 1 - row;
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* s = rgba + (static_cast<size_t>(y) * w + x) * 4;
            if (bytes == 1) { o.push_back(s[0]); continue; }
            o.push_back(s[2]); o.push_back(s[1]); o.push_back(s[0]);
            if (bytes == 4) o.push_back(s[3]);
        }
    }
    return o;
}

// The "MC2SRC" key/value entry: "<kind> <channels or bpp> <tga descriptor>".
bool readMarker(const std::vector<uint8_t>& f, std::string& kind, int& n, int& desc) {
    if (f.size() < 80) return false;
    const uint32_t off = u32(f.data() + 56), len = u32(f.data() + 60);
    if (!len || size_t(off) + len > f.size()) return false;
    for (uint32_t p = off; p + 4 <= off + len;) {
        const uint32_t l = u32(f.data() + p);
        if (p + 4 + l > off + len) return false;
        const std::string kv(reinterpret_cast<const char*>(f.data() + p + 4), l);
        if (kv.rfind("MC2SRC", 0) == 0 && kv.size() > 7) {
            char k[8] = {};
            if (sscanf(kv.c_str() + 7, "%7s %d %d", k, &n, &desc) >= 2) { kind = k; return true; }
        }
        p += 4 + ((l + 3) & ~3u);
    }
    return false;
}
} // namespace

std::optional<std::vector<uint8_t>> legacyBytesFromKtx2(const std::vector<uint8_t>& ktx2) {
    std::string kind; int n = 0, desc = 0;
    if (!readMarker(ktx2, kind, n, desc)) return std::nullopt;
    auto parsed = RenderCore::ktxParse(ktx2);
    if (!parsed.image || parsed.image->isCompressed || parsed.image->width <= 0 || parsed.image->height <= 0) return std::nullopt;
    const auto& im = *parsed.image;
    const uint8_t* px = im.pixels.data();   // mip 0, RGBA
    if (kind == "tga") return encodeTga(px, im.width, im.height, n, static_cast<uint8_t>(desc));
    if (kind == "png" || kind == "jpg") return encodePng(px, im.width, im.height, n);
    return std::nullopt;
}
} // namespace mc2::vfs
