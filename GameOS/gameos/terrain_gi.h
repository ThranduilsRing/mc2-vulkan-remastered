#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace mc2terrain::gi {
// OFFLINE ONLY (terrain_cook + mc2_tests; never in the game source list).
// The bake traces the COARSE gameplay terrain (fixed TL-BR diagonals, 128-unit
// spacing, as terrain_surface_cook.cpp), not the rendered displaced LOD0 or RT mesh.
// Output is byte-identical only for the same toolchain and process settings.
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
    for (auto b : std::as_bytes(data)) h = (h ^ std::to_integer<uint8_t>(b)) * 1099511628211ull;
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

// Shared by bake() and validatedSide(): dimensions, spans and finite, bounded heights.
inline bool validSource(const Source& s) {
    return s.vertices >= 2 && s.vertices <= 4096 && s.grid.size() == static_cast<size_t>(s.vertices) * s.vertices &&
           s.width && s.height && s.width <= 16384 && s.height <= 16384 &&
           s.rgba.size() == static_cast<size_t>(s.width) * s.height * 4 &&
           std::isfinite(s.atlasX) && std::isfinite(s.atlasY) &&
           s.atlasSpan > 0 && std::isfinite(s.atlasSpan) && s.halfMap == s.vertices * 64.f &&
           std::all_of(s.grid.begin(), s.grid.end(), [](float z) { return std::abs(z) < 1e7f; });
}

// Returns the side when bytes are a valid bake of exactly this Source, else 0.
inline uint32_t validatedSide(std::span<const uint8_t> bytes, const Source& src) {
    Header h;
    if (bytes.size() < sizeof(h)) return 0;
    std::memcpy(&h, bytes.data(), sizeof(h));
    if (!validSource(src)) return 0;
    if (h.magic != Header{}.magic || h.side < 2 || h.side > 1024 || !h.rays || h.rays > 128 ||
        bytes.size() != sizeof(h) + h.side * h.side * 8 ||
        h.vertices != src.vertices || h.halfMap != src.halfMap ||
        h.width != src.width || h.height != src.height ||
        h.atlasX != src.atlasX || h.atlasY != src.atlasY || h.atlasSpan != src.atlasSpan ||
        h.geometry != hash(src.grid) || h.colour != hash(src.rgba) ||
        h.checksum != hash(bytes.subspan(sizeof(h)))) return 0;
    return h.side;
}

// Throws std::invalid_argument on an invalid source or sampling settings.
std::vector<uint8_t> bake(const Source&, uint32_t side, uint32_t rays);
struct Sample { float r, g, b, sky; };

// CPU reference sampler for a bake (slice 2a). World coordinates: x grows east, y grows north,
// both in world units from the map centre (cell = 128 units, cell 0 = west/north edge at
// -halfMap / +halfMap). Runs validatedSide(bytes, src) first; any rejection, non-finite
// coordinate, or non-finite decoded texel in the 2x2 footprint returns nullopt (never indexes).
// Coordinates outside the atlas span clamp to the edge texel. Bilinear over texel centres,
// half->float decoded here. Spans are borrowed for the call only.
std::optional<Sample> sampleBake(std::span<const uint8_t> bytes, const Source& src, float worldX, float worldY);

// Elevated probe bake (slice 2b, offline only; nothing consumes it yet). Position frame is the
// sampleBake frame: x east, y north in world units from the map centre. height is in world units
// ABOVE the COARSE triangle surface the tracer uses at (x, y) (fixed TL-BR diagonals), not the
// rendered displaced mesh. Valid domain: converted cell coordinates (x + halfMap)/128 and
// (halfMap - y)/128 inside [0, vertices-1] inclusive (the outer edge belongs to the last cell),
// i.e. x in [-halfMap, halfMap-128], y in [128-halfMap, halfMap]; height in [kProbeMinHeight, kProbeMaxHeight].
struct ProbePos { float x, y, height; };
struct ProbeSample {
    float upper[3];   // one-bounce RGB transfer, cosine-weighted +Z hemisphere
    float lower[3];   // same for the -Z hemisphere
    float skyUp, skyDown; // escaped fraction of primary rays per hemisphere
};
constexpr float kProbeMinHeight = 0.5f, kProbeMaxHeight = 4096.f;
constexpr size_t kMaxProbes = static_cast<size_t>(1) << 20;

// Throws std::invalid_argument on an invalid source, rays 0 or > 128, more than kMaxProbes probes,
// or any non-finite / out-of-domain probe coordinate or height (no partial output). Deterministic
// for the same toolchain and process only; compare float components, not struct bytes.
std::vector<ProbeSample> bakeProbes(const Source&, std::span<const ProbePos>, uint32_t rays);

// Probe-grid interpolation (slice 2c, CPU reference, offline only; nothing consumes it yet).
// Regular lattice in the ProbePos frame. Node (i, j, k) sits at
//   x = x0 + i*dx (columns run WEST to EAST),
//   y = y0 - j*dy (rows run NORTH to SOUTH like the bake atlas: y0 is the north row, dy > 0 is the step),
//   height = h0 + k*dh above the coarse surface (the ProbePos.height contract),
// and is data[(k*ny + j)*nx + i]. nx, ny >= 2, nz >= 1, nx*ny*nz <= kMaxProbes and == data.size(),
// dx, dy, dh > 0 and finite (dh is used for the top fade even when nz == 1), x0, y0, h0 finite.
struct ProbeGrid {
    uint32_t nx, ny, nz;
    float x0, y0, dx, dy, h0, dh;
    std::span<const ProbeSample> data;
};
// weight in (0, 1]: 1 inside the lattice volume, fading at its borders. The caller blends to its
// existing lighting by weight: lit = mix(existing, s, weight).
struct ProbeFill { ProbeSample s; float weight; };

// Trilinear (bilinear when nz == 1) over the surrounding probes. Contract:
// - A probe with any non-finite component is INVALID; the valid corners' weights are renormalised.
//   Zero-weight corners are never read. nullopt when the valid corners carry no weight (all invalid,
//   or an invalid exact node whose valid neighbours weigh 0), so no NaN ever leaves.
// - Exactly on a VALID node: that probe, copied bit-exactly (signed zero kept).
// - x/y outside the lattice: clamped to the edge probes; weight fades 1 -> 0 linearly over half a
//   spacing outside the edge (d = distance outside in spacings: weight 1 - 2d); d >= 1/2 -> nullopt.
// - Below h0: clamped, weight 1. Above the top layer h0 + (nz-1)*dh: weight fades 1 -> 0 linearly over one
//   full dh (d in dh: weight 1 - d); d >= 1 -> nullopt.
// - A query equal to the float node coordinate (x0 + i*dx, y0 - j*dy, h0 + k*dh) on an axis snaps to that
//   node on that axis; nothing else is snapped. A grid whose spacing is under 4 ulp of its largest
//   endpoint coordinate (distinct nodes could collapse) or whose far node is non-finite is invalid.
// - Simultaneous fades multiply. An invalid grid, a non-finite input or a non-finite intermediate
//   (huge coordinates) returns nullopt before any index is formed.
// Non-goal: no cliff-aware occlusion (height-above-ground is the key); leakage mitigation is the
// invalid-probe renormalisation only.
std::optional<ProbeFill> sampleProbeGrid(const ProbeGrid&, float x, float y, float height);

// Probe-grid sidecar v1 (slice 3, offline only; nothing reads it at runtime). Little-endian,
// <stem>.gi: a 64-byte SidecarHeader followed by count ProbeSample records in ProbeGrid::data order.
struct SidecarHeader {
    uint32_t magic = 0x31504947; // GIP1
    uint32_t version = 1;
    uint64_t source;             // sourceHash(Source) of the bake input the probes were traced against
    uint32_t nx, ny, nz;
    float x0, y0, dx, dy, h0, dh;
    uint32_t count;              // nx*ny*nz
    uint64_t payload;            // hash() of the ProbeSample bytes
};
static_assert(sizeof(SidecarHeader) == 64 && sizeof(ProbeSample) == 32);
constexpr size_t kMaxSidecarBytes = sizeof(SidecarHeader) + kMaxProbes * sizeof(ProbeSample);

// hash() over everything validSource() checks: grid and atlas hashes plus dimensions and atlas placement.
uint64_t sourceHash(const Source&);

// Throws std::invalid_argument on an invalid source or grid (same rules as sampleProbeGrid's grid check:
// dims, spacing, resolvable axes, data.size() == nx*ny*nz, at most kMaxProbes). Returns the file bytes.
std::vector<uint8_t> writeProbeGridSidecar(const ProbeGrid&, const Source&);

// Returns the grid with data pointing into `storage` (resized here; kept alive by the caller), or nullopt
// for: short/oversized bytes, wrong magic or version, invalid source, Source hash mismatch, dims or count
// overflow (checked in uint64), count != nx*ny*nz, size != header + count records, payload hash mismatch,
// or a grid sampleProbeGrid would reject. Probe values (including non-finite) are returned bit-exactly.
std::optional<ProbeGrid> readProbeGridSidecar(std::span<const uint8_t> bytes, const Source&, std::vector<ProbeSample>& storage);
} // namespace mc2terrain::gi
