#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace mc2terrain::gi {
// Little-endian terrain-only v1. Texel centres cover the outer vertex span,
// west to east, north to south. Payload is linear RGBA16F (bounce RGB, sky).
struct Header {
    uint32_t magic = 0x31494754; // TGI1
    uint32_t side, rays, vertices;
    float atlasX, atlasY, atlasSpan, halfMap;
    uint32_t width, height;
    uint64_t geometry, colour, checksum;
};
static_assert(sizeof(Header) == 64 && std::endian::native == std::endian::little);
constexpr size_t maxBytes = sizeof(Header) + 1024 * 1024 * 8;

template<class T> uint64_t hash(std::span<const T> data) {
    uint64_t h = 14695981039346656037ull;
    for (auto b : std::as_bytes(data)) h = (h ^ uint8_t(b)) * 1099511628211ull;
    return h;
}

struct Source {
    std::span<const float> grid;
    uint32_t vertices;
    float halfMap;
    std::span<const uint8_t> rgba;
    uint32_t width, height;
    float atlasX, atlasY, atlasSpan;
};

inline uint32_t validatedSide(std::span<const uint8_t> bytes, const Source& src) {
    Header h;
    if (bytes.size() < sizeof(h)) return 0;
    std::memcpy(&h, bytes.data(), sizeof(h));
    if (h.magic != Header{}.magic || h.side < 2 || h.side > 1024 || !h.rays || h.rays > 128 ||
        bytes.size() != sizeof(h) + h.side * h.side * 8 ||
        h.vertices != src.vertices || h.halfMap != src.halfMap ||
        h.width != src.width || h.height != src.height ||
        h.atlasX != src.atlasX || h.atlasY != src.atlasY || h.atlasSpan != src.atlasSpan ||
        h.geometry != hash(src.grid) || h.colour != hash(src.rgba) ||
        h.checksum != hash(bytes.subspan(sizeof(h)))) return 0;
    return h.side;
}

std::vector<uint8_t> bake(const Source&, uint32_t side, uint32_t rays);
void setMission(std::vector<uint8_t> bytes);
std::span<const uint8_t> mission();
} // namespace mc2terrain::gi
