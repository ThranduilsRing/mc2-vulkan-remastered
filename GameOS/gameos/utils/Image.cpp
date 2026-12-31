// CPU image container plus the TGA and BMP decoders. PNG and JPG are decoded
// by the platform files (loadWIC / loadWICFromMemory).
//
// Every decoder builds its result in a private buffer and only hands it to the
// Image once it is complete, so a failed load never leaves a half filled image.
// All input is untrusted: sizes come from the headers, so every size is checked
// before it is used for an allocation or a read.
#include "utils/Image.h"

#include "Platform/DataPath.hpp"
#include "mc2_czstring.h"
#include "utils/image_limits.h"

#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <vector>

namespace {

unsigned readLE16(const unsigned char *p)
{
    return static_cast<unsigned>(p[0]) | (static_cast<unsigned>(p[1]) << 8);
}

std::uint32_t readLE32(const unsigned char *p)
{
    return static_cast<std::uint32_t>(p[0])
         | (static_cast<std::uint32_t>(p[1]) << 8)
         | (static_cast<std::uint32_t>(p[2]) << 16)
         | (static_cast<std::uint32_t>(p[3]) << 24);
}

// Closes the file on every way out of a loader.
struct FileCloser
{
    FILE *file;
    explicit FileCloser(FILE *f) : file(f) {}
    ~FileCloser() { if (file) std::fclose(file); }
    FileCloser(const FileCloser &) = delete;
    FileCloser &operator=(const FileCloser &) = delete;
};

// A finished decode, waiting to be moved into an Image.
struct Decoded
{
    std::unique_ptr<unsigned char[]> pixels;
    long width = 0;
    long height = 0;
    FORMAT format = FORMAT_NONE;
};

std::unique_ptr<unsigned char[]> allocateBytes(size_t count)
{
    return std::unique_ptr<unsigned char[]>(new (std::nothrow) unsigned char[count]);
}

// Reads up to limit bytes (less at the end of the file) in modest steps, so a
// header that claims a huge image cannot force a huge allocation up front.
std::vector<unsigned char> readUpTo(FILE *file, size_t limit)
{
    constexpr size_t kStep = size_t{1} << 16;
    std::vector<unsigned char> data;
    while (data.size() < limit) {
        const size_t want = std::min(kStep, limit - data.size());
        const size_t old = data.size();
        data.resize(old + want);
        const size_t got = std::fread(data.data() + old, 1, want, file);
        data.resize(old + got);
        if (got < want) break;
    }
    return data;
}

// ---------------------------------------------------------------------------
// TGA
constexpr size_t kTgaHeaderSize = 18;
constexpr unsigned kTgaTopRowFirst = 0x20;

struct TgaInfo
{
    unsigned idLength = 0;
    unsigned width = 0;
    unsigned height = 0;
    unsigned bpp = 0;
    unsigned flags = 0;
    bool packed = false;
    FORMAT format = FORMAT_NONE;
    size_t outBytes = 0;
};

bool parseTgaHeader(const unsigned char *h, TgaInfo &info)
{
    const unsigned kind = h[2];
    const unsigned bpp = h[16];
    const bool anyDepth = bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32;
    switch (kind) {
    case 2:
    case 10:
        if (!anyDepth) return false;
        break;
    case 11:
        if (bpp != 8) return false;
        break;
    default:
        return false;
    }
    const unsigned w = readLE16(h + 12);
    const unsigned ht = readLE16(h + 14);
    size_t bytes = 0;
    if (!mc2::image::tgaDecodedBytes(w, ht, bpp, bytes)) return false;

    info.idLength = h[0];
    info.width = w;
    info.height = ht;
    info.bpp = bpp;
    info.flags = h[17];
    info.packed = kind != 2;
    info.format = bpp == 8 ? FORMAT_I8 : (bpp == 24 ? FORMAT_RGB8 : FORMAT_RGBA8);
    info.outBytes = bytes;
    return true;
}

// One stored pixel to its output form (at most four bytes).
void convertTgaPixel(const TgaInfo &info, const unsigned char *s, unsigned char *d)
{
    switch (info.bpp) {
    case 8:
        d[0] = s[0];
        break;
    case 16: {
        const unsigned v = readLE16(s);
        d[0] = static_cast<unsigned char>(((v >> 10) & 0x1F) << 3);
        d[1] = static_cast<unsigned char>(((v >> 5) & 0x1F) << 3);
        d[2] = static_cast<unsigned char>((v & 0x1F) << 3);
        d[3] = (!(info.flags & 0x0F) || (v & 0x8000u)) ? 255 : 0;
        break;
    }
    case 24:
        d[0] = s[2];
        d[1] = s[1];
        d[2] = s[0];
        break;
    default:  // 32
        d[0] = s[2];
        d[1] = s[1];
        d[2] = s[0];
        d[3] = s[3];
        break;
    }
}

// Upper bound of payload bytes a packed image can use (every pixel its own packet).
size_t tgaPayloadLimit(const TgaInfo &info)
{
    const size_t pixels = static_cast<size_t>(info.width) * info.height;
    const size_t perPixel = info.bpp / 8;
    return info.packed ? pixels * (perPixel + 1) : pixels * perPixel;
}

// src is the data after the header and id text. Null when it is too short.
std::unique_ptr<unsigned char[]> decodeTga(const TgaInfo &info, const unsigned char *src, size_t srcLen)
{
    const size_t pixelCount = static_cast<size_t>(info.width) * info.height;
    const size_t srcBpp = info.bpp / 8;
    const size_t dstBpp = static_cast<size_t>(getBytesPerPixel(info.format));

    auto out = allocateBytes(info.outBytes);
    if (!out) return nullptr;
    unsigned char *dst = out.get();

    if (!info.packed) {
        if (srcLen / srcBpp < pixelCount) return nullptr;
        for (size_t i = 0; i < pixelCount; ++i)
            convertTgaPixel(info, src + i * srcBpp, dst + i * dstBpp);
    } else {
        size_t pos = 0;
        size_t done = 0;
        while (done < pixelCount) {
            if (pos >= srcLen) return nullptr;  // data ended before the image was full
            const unsigned head = src[pos++];
            size_t count = static_cast<size_t>(head & 0x7F) + 1;
            if (head & 0x80) {
                if (srcLen - pos < srcBpp) return nullptr;
                unsigned char px[4];
                convertTgaPixel(info, src + pos, px);
                pos += srcBpp;
                count = std::min(count, pixelCount - done);  // surplus pixels are dropped
                for (; count > 0; --count, ++done)
                    std::memcpy(dst + done * dstBpp, px, dstBpp);
            } else {
                for (; count > 0 && done < pixelCount; --count, ++done) {
                    if (srcLen - pos < srcBpp) return nullptr;
                    convertTgaPixel(info, src + pos, dst + done * dstBpp);
                    pos += srcBpp;
                }
            }
        }
    }

    if (info.flags & 0x10) {
        for (size_t y = 0; y < info.height; ++y) {
            auto *row = dst + y * info.width * dstBpp;
            for (size_t x = 0; x < info.width / 2; ++x)
                std::swap_ranges(row + x * dstBpp, row + (x + 1) * dstBpp, row + (info.width - 1 - x) * dstBpp);
        }
    }
    if (!(info.flags & kTgaTopRowFirst)) {
        // Stored bottom row first: turn it so the top row comes first.
        const size_t rowBytes = static_cast<size_t>(info.width) * dstBpp;
        for (size_t r = 0; r < info.height / 2; ++r) {
            unsigned char *upper = dst + r * rowBytes;
            unsigned char *lower = dst + (info.height - 1 - r) * rowBytes;
            std::swap_ranges(upper, upper + rowBytes, lower);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// BMP
constexpr size_t kBmpHeaderSize = 54;
constexpr std::uint32_t kBmpMaxSide = 65536;
constexpr std::uint64_t kBmpMaxBytes = std::uint64_t{1} << 30;

// Moves to an absolute offset counted from where the BMP started.
bool seekFromStart(FILE *file, long base, std::uint32_t offset)
{
    const std::uint64_t target = static_cast<std::uint64_t>(base) + offset;
    if (target > static_cast<std::uint64_t>(LONG_MAX)) return false;
    return std::fseek(file, static_cast<long>(target), SEEK_SET) == 0;
}

bool decodeBmp(FILE *file, Decoded &result)
{
    long base = std::ftell(file);
    if (base < 0) base = 0;

    unsigned char head[kBmpHeaderSize];
    if (std::fread(head, 1, sizeof(head), file) != sizeof(head)) return false;
    if (head[0] != 'B' || head[1] != 'M') return false;

    const std::uint32_t pixelOffset = readLE32(head + 10);
    const std::uint32_t infoSize = readLE32(head + 14);
    const std::uint32_t w = readLE32(head + 18);
    const std::uint32_t h = readLE32(head + 22);
    const unsigned bits = readLE16(head + 28);
    const std::uint32_t compression = readLE32(head + 30);
    const std::uint32_t colorsUsed = readLE32(head + 46);

    if (w == 0 || w > kBmpMaxSide || h == 0 || h > kBmpMaxSide) return false;
    if (static_cast<std::uint64_t>(w) * h * 4 > kBmpMaxBytes) return false;

    FORMAT outFormat;
    size_t srcBpp;
    unsigned char palette[256 * 4];
    std::uint32_t paletteCount = 0;
    if (bits == 24) {
        outFormat = FORMAT_RGB8;
        srcBpp = 3;
    } else if (bits == 32) {
        outFormat = FORMAT_RGBA8;
        srcBpp = 4;
    } else if (bits == 8) {
        if (compression != 0 || infoSize < 40) return false;
        paletteCount = colorsUsed == 0 ? 256 : colorsUsed;
        if (paletteCount > 256) return false;
        if (!seekFromStart(file, base, 14 + infoSize)) return false;
        const size_t paletteBytes = static_cast<size_t>(paletteCount) * 4;
        if (std::fread(palette, 1, paletteBytes, file) != paletteBytes) return false;
        outFormat = FORMAT_RGB8;
        srcBpp = 1;
    } else {
        return false;
    }

    if (!seekFromStart(file, base, pixelOffset)) return false;

    const size_t width = w;
    const size_t height = h;
    const size_t dstBpp = static_cast<size_t>(getBytesPerPixel(outFormat));
    const size_t rowData = width * srcBpp;
    const size_t rowStride = (rowData + 3) & ~size_t{3};

    auto out = allocateBytes(width * height * dstBpp);
    if (!out) return false;
    std::vector<unsigned char> row(rowStride);

    // Rows are stored bottom up; the padding after the last stored row may be missing.
    for (size_t i = 0; i < height; ++i) {
        const size_t want = (i + 1 == height) ? rowData : rowStride;
        if (std::fread(row.data(), 1, want, file) != want) return false;
        unsigned char *d = out.get() + (height - 1 - i) * width * dstBpp;
        for (size_t x = 0; x < width; ++x) {
            const unsigned char *s = row.data() + x * srcBpp;
            unsigned char *o = d + x * dstBpp;
            if (srcBpp == 1) {
                if (s[0] >= paletteCount) return false;  // index without a palette entry
                const unsigned char *entry = palette + static_cast<size_t>(s[0]) * 4;
                o[0] = entry[2];
                o[1] = entry[1];
                o[2] = entry[0];
            } else {
                o[0] = s[2];
                o[1] = s[1];
                o[2] = s[0];
                if (srcBpp == 4) o[3] = s[3];
            }
        }
    }

    result.pixels = std::move(out);
    result.width = static_cast<long>(w);
    result.height = static_cast<long>(h);
    result.format = outFormat;
    return true;
}

// Text after the last dot of the last path component, or null.
const char *fileExtension(const char *path)
{
    const char *dot = nullptr;
    for (const char *p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') dot = nullptr;
        else if (*p == '.') dot = p;
    }
    return dot ? dot + 1 : nullptr;
}

}  // namespace

// ---------------------------------------------------------------------------
void Image::clear()
{
    pixels.reset();
    width = 0;
    height = 0;
    format = FORMAT_NONE;
}

unsigned char *Image::create(FORMAT newFormat, int w, int h)
{
    const size_t bpp = static_cast<size_t>(getBytesPerPixel(newFormat));
    if (bpp == 0 || w <= 0 || h <= 0) {
        clear();
        return nullptr;
    }
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    if (count > SIZE_MAX / bpp) {
        clear();
        return nullptr;
    }
    auto buffer = allocateBytes(count * bpp);
    if (!buffer) {
        clear();
        return nullptr;
    }
    pixels = std::move(buffer);
    width = w;
    height = h;
    format = newFormat;
    return pixels.get();
}

bool Image::loadFromFile(mc2::czstring path)
{
    clear();
    if (!path) return false;
    const char *ext = fileExtension(path);
    if (!ext) return false;
    if (SDL_strcasecmp(ext, "tga") == 0) return loadTGA(path);
    if (SDL_strcasecmp(ext, "bmp") == 0) return loadBMP(path);
    if (SDL_strcasecmp(ext, "png") == 0) return loadPNG(path);
    if (SDL_strcasecmp(ext, "jpg") == 0 || SDL_strcasecmp(ext, "jpeg") == 0) return loadJPG(path);
    return false;
}

bool Image::loadTGA(mc2::czstring path)
{
    clear();
    if (!path) return false;
    FILE *file = mc2::platform::OpenData(path, "rb");
    if (!file) return false;
    return loadTGA(file);
}

bool Image::loadBMP(mc2::czstring path)
{
    clear();
    if (!path) return false;
    FILE *file = mc2::platform::OpenData(path, "rb");
    if (!file) return false;
    return this->loadBMP(file);
}

bool Image::loadPNG(mc2::czstring path)
{
    clear();
    if (!path) return false;
    return loadWIC(path);
}

bool Image::loadJPG(mc2::czstring path)
{
    clear();
    if (!path) return false;
    return loadWIC(path);
}

bool Image::loadPNG(const unsigned char *data, size_t length)
{
    // Checks its input itself and starts with an empty image, so a failed load leaves none.
    return loadWICFromMemory(data, length);
}

auto Image::loadTGA(FILE *file) -> bool
{
    if (!file) return false;
    FileCloser closer(file);

    unsigned char head[kTgaHeaderSize];
    if (std::fread(head, 1, sizeof(head), file) != sizeof(head)) return false;
    TgaInfo info;
    if (!parseTgaHeader(head, info)) return false;

    // Skip the id text; seeking past the end just leaves nothing to read.
    if (info.idLength != 0 && std::fseek(file, static_cast<long>(info.idLength), SEEK_CUR) != 0)
        return false;

    const std::vector<unsigned char> payload = readUpTo(file, tgaPayloadLimit(info));
    if (payload.empty()) return false;
    auto decoded = decodeTga(info, payload.data(), payload.size());
    if (!decoded) return false;

    pixels = std::move(decoded);
    width = static_cast<long>(info.width);
    height = static_cast<long>(info.height);
    format = info.format;
    return true;
}

bool Image::loadTGA(const unsigned char *data, size_t length)
{
    if (!data || length <= kTgaHeaderSize) return false;
    TgaInfo info;
    if (!parseTgaHeader(data, info)) return false;

    const size_t skip = kTgaHeaderSize + info.idLength;
    if (skip >= length) return false;  // no pixel data at all
    auto decoded = decodeTga(info, data + skip, length - skip);
    if (!decoded) return false;

    pixels = std::move(decoded);
    width = static_cast<long>(info.width);
    height = static_cast<long>(info.height);
    format = info.format;
    return true;
}

auto Image::loadBMP(FILE *file) -> bool
{
    if (!file) return false;
    FileCloser closer(file);

    Decoded decoded;
    if (!decodeBmp(file, decoded)) return false;

    pixels = std::move(decoded.pixels);
    width = decoded.width;
    height = decoded.height;
    format = decoded.format;
    return true;
}
