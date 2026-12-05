// Lossless packed textures (tools/assets/pack_assets.py) are stored as "<name>.tga.ktx2" / ".png.ktx2" / ".jpg.ktx2"; the VFS serves
// them at the original's key and rung. Legacy readers (UI sheets, terrain masks, mission previews, TGA header probes) keep parsing
// TGA / PNG bytes, so the bytes are rebuilt here from mip 0 with the original's channel count and row order.
#include "vfs.h"
#include "../RenderCore/KtxLoader.h"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::vfs {
namespace {
using Bytes = std::vector<uint8_t>;

uint32_t u32(std::span<const uint8_t> f, size_t at) { uint32_t v = 0; std::memcpy(&v, f.data() + at, sizeof(v)); return v; }
void put16(Bytes& o, uint32_t v) { o.push_back(static_cast<uint8_t>(v)); o.push_back(static_cast<uint8_t>(v >> 8)); }
void put32be(Bytes& o, uint32_t v) { for (int s = 24; s >= 0; s -= 8) o.push_back(static_cast<uint8_t>(v >> s)); }

uint32_t crc32(std::span<const uint8_t> data, uint32_t c = 0) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) { uint32_t v = i; for (int k = 0; k < 8; ++k) v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1; t[i] = v; }
        return t;
    }();
    c = ~c;
    for (const uint8_t b : data) c = table[(c ^ b) & 0xff] ^ (c >> 8);
    return ~c;
}

void chunk(Bytes& o, std::string_view type, const Bytes& data) {
    put32be(o, static_cast<uint32_t>(data.size()));
    const size_t at = o.size();
    o.insert(o.end(), type.begin(), type.end());
    o.insert(o.end(), data.begin(), data.end());
    put32be(o, crc32(std::span<const uint8_t>(o).subspan(at)));
}

// PNG, 8-bit, stored (uncompressed) deflate blocks: the pixels are what matters, readers inflate it like any other PNG.
Bytes encodePng(std::span<const uint8_t> rgba, uint32_t w, uint32_t h, size_t channels) {
    Bytes raw;
    raw.reserve(static_cast<size_t>(h) * (1 + static_cast<size_t>(w) * channels));
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);
        for (uint32_t x = 0; x < w; ++x) {
            const auto s = rgba.subspan((static_cast<size_t>(y) * w + x) * 4, channels);
            raw.insert(raw.end(), s.begin(), s.end());
        }
    }
    Bytes z{0x78, 0x01};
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
        z.insert(z.end(), raw.begin() + static_cast<ptrdiff_t>(i), raw.begin() + static_cast<ptrdiff_t>(i + n));
    }
    put32be(z, (b << 16) | a);
    Bytes out{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    Bytes ihdr;
    put32be(ihdr, w); put32be(ihdr, h);
    ihdr.insert(ihdr.end(), {8, static_cast<uint8_t>(channels == 4 ? 6 : 2), 0, 0, 0});
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

Bytes encodeTga(std::span<const uint8_t> rgba, uint32_t w, uint32_t h, size_t bpp, uint8_t desc) {
    Bytes o(18, 0);
    o[2] = bpp == 8 ? 3 : 2;   // 8-bit grayscale masks are stored with R = G = B
    o[12] = static_cast<uint8_t>(w); o[13] = static_cast<uint8_t>(w >> 8);
    o[14] = static_cast<uint8_t>(h); o[15] = static_cast<uint8_t>(h >> 8);
    o[16] = static_cast<uint8_t>(bpp); o[17] = desc;
    const size_t bytes = bpp / 8;
    o.reserve(18 + static_cast<size_t>(w) * h * bytes);
    const bool topDown = (desc & 0x20) != 0;
    for (uint32_t row = 0; row < h; ++row) {
        const uint32_t y = topDown ? row : h - 1 - row;
        for (uint32_t x = 0; x < w; ++x) {
            const auto s = rgba.subspan((static_cast<size_t>(y) * w + x) * 4, 4);
            if (bytes == 1) { o.push_back(s[0]); continue; }
            o.push_back(s[2]); o.push_back(s[1]); o.push_back(s[0]);
            if (bytes == 4) o.push_back(s[3]);
        }
    }
    return o;
}

struct Marker { std::string kind; size_t n = 0; int desc = 0; };

// The "MC2SRC" key/value entry: "<kind> <channels or bpp> <tga descriptor>".
std::optional<Marker> readMarker(std::span<const uint8_t> f) {
    if (f.size() < 80) return std::nullopt;
    const size_t off = u32(f, 56), len = u32(f, 60);
    if (!len || off + len > f.size()) return std::nullopt;
    for (size_t p = off; p + 4 <= off + len;) {
        const size_t l = u32(f, p);
        if (p + 4 + l > off + len) return std::nullopt;
        const std::string_view kv(reinterpret_cast<const char*>(f.data() + p + 4), l);
        if (kv.starts_with("MC2SRC") && kv.size() > 7) {
            const auto fields = kv.substr(7, kv.find('\0', 7) == std::string_view::npos ? std::string_view::npos : kv.find('\0', 7) - 7);
            const auto sp1 = fields.find(' ');
            const auto sp2 = sp1 == std::string_view::npos ? sp1 : fields.find(' ', sp1 + 1);
            Marker m;
            m.kind = std::string(fields.substr(0, sp1));
            if (sp1 != std::string_view::npos) {
                const auto nEnd = sp2 == std::string_view::npos ? fields.size() : sp2;
                std::from_chars(fields.data() + sp1 + 1, fields.data() + nEnd, m.n);
                if (sp2 != std::string_view::npos) std::from_chars(fields.data() + sp2 + 1, fields.data() + fields.size(), m.desc);
            }
            if (m.n) return m;
        }
        p += 4 + ((l + 3) & ~size_t{3});
    }
    return std::nullopt;
}
} // namespace

std::optional<std::vector<uint8_t>> legacyBytesFromKtx2(const std::vector<uint8_t>& ktx2) {
    const auto marker = readMarker(ktx2);
    if (!marker) return std::nullopt;
    auto parsed = RenderCore::ktxParse(ktx2);
    if (!parsed.image || parsed.image->width <= 0 || parsed.image->height <= 0) return std::nullopt;
    const auto& im = *parsed.image;
    // A BC7 / BC5 recook (tools/assets/bc_cook.py) hands the readers the pixels the GPU samples, decoded from mip 0.
    Bytes decoded;
    if (im.isCompressed && !RenderCore::ktxDecodeBlocksToRgba8(im, 0, decoded)) return std::nullopt;
    const auto px = im.isCompressed ? std::span<const uint8_t>(decoded) : std::span<const uint8_t>(im.pixels);   // mip 0, RGBA
    const auto w = static_cast<uint32_t>(im.width), h = static_cast<uint32_t>(im.height);
    if (marker->kind == "tga") return encodeTga(px, w, h, marker->n, static_cast<uint8_t>(marker->desc));
    if (marker->kind == "png" || marker->kind == "jpg") return encodePng(px, w, h, marker->n);
    return std::nullopt;
}
} // namespace mc2::vfs
