#include "terrain_gi.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mc2terrain::gi {
namespace {
struct Vec {
    float x, y, z;
    Vec operator+(Vec b) const { return {x+b.x, y+b.y, z+b.z}; }
    Vec operator*(float f) const { return {x*f, y*f, z*f}; }
    Vec unit() const { return *this * (1.f / std::sqrt(x*x + y*y + z*z)); }
};
struct Plane {
    float z, dx, dy;
    Vec normal() const { return Vec{-dx, -dy, 1}.unit(); }
};

// Coarse RT mesh, TL-BR diagonal. Work in cell units on all three axes.
struct Terrain {
    const Source& s;
    int cells;
    float peak;
    Plane plane(int x, int y, bool lower) const {
        const float* p = s.grid.data() + y*s.vertices + x;
        const float a = p[0], b = p[1], c = p[s.vertices], d = p[s.vertices+1];
        return {a/128, (lower ? d-c : b-a)/128, (lower ? c-a : d-b)/128};
    }

    // Traverse cells in increasing ray distance. Test each plane only inside
    // its half of this cell. Leaving the map or clearing its peak sees sky.
    bool hit(Vec o, Vec dir, Vec& point, Vec& normal) const {
        if (dir.z >= 0 && o.z >= peak) return false;
        // An origin exactly on the outer edge belongs to the last cell.
        int x = o.x == float(cells) ? cells - 1 : int(o.x), y = o.y == float(cells) ? cells - 1 : int(o.y);
        float enter = 0;
        while (x >= 0 && y >= 0 && x < cells && y < cells) {
            const float tx = dir.x == 0 ? INFINITY : (x + (dir.x > 0) - o.x) / dir.x;
            const float ty = dir.y == 0 ? INFINITY : (y + (dir.y > 0) - o.y) / dir.y;
            float end = std::min(tx, ty);
            bool found = false;
            for (bool lower : {false, true}) {
                const Plane p = plane(x, y, lower);
                const float denom = dir.z - dir.x*p.dx - dir.y*p.dy;
                if (denom >= 0) continue;
                const float t = (p.z - o.z + (o.x-x)*p.dx + (o.y-y)*p.dy) / denom;
                if (t < enter || t > end) continue;
                const Vec q = o + dir*t;
                if ((q.y-y > q.x-x) != lower) continue;
                point = q;
                normal = p.normal();
                found = true;
                end = t;
            }
            if (found) return true;
            if (!std::isfinite(end) || (dir.z >= 0 && o.z + dir.z*end >= peak)) break;
            if (tx <= ty) x += dir.x > 0 ? 1 : -1;
            if (ty <= tx) y += dir.y > 0 ? 1 : -1;
            enter = end;
        }
        return false;
    }

    Vec reflectance(Vec q) const {
        const float u = (128*q.x - s.halfMap - s.atlasX)/s.atlasSpan;
        const float v = (s.atlasY - s.halfMap + 128*q.y)/s.atlasSpan;
        if (!(u >= 0 && u < 1 && v >= 0 && v < 1)) return {};
        auto c = s.rgba.data() + 4*(size_t(v*s.height)*s.width + size_t(u*s.width));
        // Only borrow hue from the prelit atlas. Bound gain and suppress black.
        return Vec{float(c[0]), float(c[1]), float(c[2])} * (0.4f/std::max<int>(32, std::max({c[0], c[1], c[2]})));
    }
};

// Ray-origin bias scaled to the binary32 spacing at the origin's elevation, so it
// survives at high cell-space z (a fixed 1e-4 rounds away near z ~ 2048).
Vec lift(Vec p) {
    const float ulp = std::nextafter(std::abs(p.z), INFINITY) - std::abs(p.z);
    return {p.x, p.y, p.z + std::max(1e-4f, 8*ulp)};
}

Vec cosine(Vec n, float u, float angle) {
    const Vec t = Vec{n.z, 0, -n.x}.unit();
    const Vec b{n.y*t.z, n.z*t.x-n.x*t.z, -n.y*t.x};
    return n*std::sqrt(1-u) + (t*std::cos(angle) + b*std::sin(angle))*std::sqrt(u);
}

// Positive unit interval, rounded to nearest binary16 including subnormals.
uint16_t half(float x) {
    if (x < 0x1p-14f) return uint16_t(std::lround(x*0x1p24f));
    return uint16_t((std::bit_cast<uint32_t>(x) - 0x38000000u + 4096) >> 13);
}
} // namespace

std::vector<uint8_t> bake(const Source& s, uint32_t side, uint32_t rays) {
    if (side < 2 || side > 1024 || !rays || rays > 128 || !validSource(s))
        throw std::invalid_argument("invalid terrain GI source or sampling settings");
    const Terrain terrain{s, int(s.vertices)-1, *std::max_element(s.grid.begin(), s.grid.end())/128};
    std::vector<uint8_t> bytes(sizeof(Header) + side*side*8);
    for (uint32_t i = 0; i < side*side; ++i) {
        const float x = (i%side + .5f)*terrain.cells/side, y = (i/side + .5f)*terrain.cells/side;
        const float fx = x-int(x), fy = y-int(y);
        const Plane p = terrain.plane(int(x), int(y), fy > fx);
        const Vec o = lift(Vec{x, y, p.z + fx*p.dx + fy*p.dy});
        const Vec n = p.normal();
        Vec sum{};
        float sky = 0;
        uint32_t seed = i;
        auto random = [&] {
            seed = seed*1664525u + 1013904223u;
            return float(seed >> 8) / 16777216.f;
        };
        const float phase = random()*6.2831853f;
        for (uint32_t r = 0; r < rays; ++r) {
            Vec q, normal, unused, unusedNormal;
            const Vec d = cosine(n, (r+.5f)/rays, phase + r*2.3999632f);
            if (!terrain.hit(o, d, q, normal)) { ++sky; continue; }
            const float u = random();
            if (!terrain.hit(lift(q), cosine(normal, u, random()*6.2831853f), unused, unusedNormal))
                sum = sum + terrain.reflectance(q);
        }
        const uint16_t pixel[]{half(sum.x/rays), half(sum.y/rays), half(sum.z/rays), half(sky/rays)};
        std::memcpy(bytes.data() + sizeof(Header) + i*8, pixel, sizeof(pixel));
    }
    Header h{};
    h.side = side; h.rays = rays; h.vertices = s.vertices;
    h.atlasX = s.atlasX; h.atlasY = s.atlasY; h.atlasSpan = s.atlasSpan; h.halfMap = s.halfMap;
    h.width = s.width; h.height = s.height;
    h.geometry = hash(s.grid); h.colour = hash(s.rgba);
    h.checksum = hash(std::span<const uint8_t>(bytes).subspan(sizeof(h)));
    std::memcpy(bytes.data(), &h, sizeof(h));
    return bytes;
}
std::vector<ProbeSample> bakeProbes(const Source& s, std::span<const ProbePos> probes, uint32_t rays) {
    if (!rays || rays > 128 || probes.size() > kMaxProbes || !validSource(s))
        throw std::invalid_argument("invalid terrain GI source or sampling settings");
    const int cells = int(s.vertices) - 1;
    // Same cell conversion as sampleBake: cell x grows east, cell y grows south.
    const auto cellX = [&](const ProbePos& p) { return (p.x + s.halfMap) / 128.f; };
    const auto cellY = [&](const ProbePos& p) { return (s.halfMap - p.y) / 128.f; };
    for (const ProbePos& p : probes) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.height) ||
            !(p.height >= kProbeMinHeight && p.height <= kProbeMaxHeight) ||
            !(cellX(p) >= 0 && cellX(p) <= cells && cellY(p) >= 0 && cellY(p) <= cells))
            throw std::invalid_argument("invalid terrain GI probe");
    }
    const Terrain terrain{s, cells, *std::max_element(s.grid.begin(), s.grid.end())/128};
    std::vector<ProbeSample> out(probes.size());
    for (size_t i = 0; i < probes.size(); ++i) {
        const float x = cellX(probes[i]), y = cellY(probes[i]);
        const int cx = std::min(int(x), cells - 1), cy = std::min(int(y), cells - 1);
        const float fx = x - cx, fy = y - cy;
        const Plane p = terrain.plane(cx, cy, fy > fx);
        const Vec o = lift(Vec{x, y, p.z + fx*p.dx + fy*p.dy + probes[i].height/128});
        uint32_t seed = uint32_t(i);
        auto random = [&] {
            seed = seed*1664525u + 1013904223u;
            return float(seed >> 8) / 16777216.f;
        };
        const float phase = random()*6.2831853f;
        ProbeSample& res = out[i];
        for (int hemi = 0; hemi < 2; ++hemi) {
            const Vec axis{0, 0, hemi ? -1.f : 1.f};
            Vec sum{};
            float sky = 0;
            for (uint32_t r = 0; r < rays; ++r) {
                Vec q, normal, unused, unusedNormal;
                const Vec d = cosine(axis, (r+.5f)/rays, phase + r*2.3999632f);
                if (!terrain.hit(o, d, q, normal)) { ++sky; continue; }
                const float u = random();
                if (!terrain.hit(lift(q), cosine(normal, u, random()*6.2831853f), unused, unusedNormal))
                    sum = sum + terrain.reflectance(q);
            }
            float* rgb = hemi ? res.lower : res.upper;
            rgb[0] = sum.x/rays; rgb[1] = sum.y/rays; rgb[2] = sum.z/rays;
            (hemi ? res.skyDown : res.skyUp) = sky/rays;
        }
    }
    return out;
}

namespace {
float unhalf(uint16_t h) {
    const int e = (h >> 10) & 31;
    const float m = float(h & 1023);
    const float v = e == 0 ? m * 0x1p-24f : e == 31 ? (m ? std::nanf("") : INFINITY) : (1024 + m) * std::ldexp(1.f, e - 25);
    return (h & 0x8000) ? -v : v;
}
} // namespace

std::optional<Sample> sampleBake(std::span<const uint8_t> bytes, const Source& src, float worldX, float worldY) {
    const uint32_t side = validatedSide(bytes, src);
    if (!side || !std::isfinite(worldX) || !std::isfinite(worldY)) return std::nullopt;
    const float cells = float(src.vertices - 1);
    // Texel i has its centre at (i + .5) * cells / side cells, so texel space is cell * side / cells - .5.
    const auto texelSpace = [&](float cell) {
        return std::clamp(cell * side / cells - .5f, 0.f, float(side - 1));
    };
    const float tx = texelSpace((worldX + src.halfMap) / 128.f), ty = texelSpace((src.halfMap - worldY) / 128.f);
    const uint32_t x0 = std::min(uint32_t(tx), side - 1), y0 = std::min(uint32_t(ty), side - 1);
    const uint32_t x1 = std::min(x0 + 1, side - 1), y1 = std::min(y0 + 1, side - 1);
    const float fx = tx - x0, fy = ty - y0;
    float out[4]{};
    const uint32_t xs[]{x0, x1, x0, x1}, ys[]{y0, y0, y1, y1};
    const float w[]{(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
    for (int t = 0; t < 4; ++t) {
        uint16_t px[4];
        std::memcpy(px, bytes.data() + sizeof(Header) + (size_t(ys[t]) * side + xs[t]) * 8, sizeof(px));
        for (int c = 0; c < 4; ++c) {
            const float v = unhalf(px[c]);
            if (!std::isfinite(v)) return std::nullopt;
            if (w[t] > 0) out[c] += w[t] * v;
        }
    }
    return Sample{out[0], out[1], out[2], out[3]};
}

namespace {
bool probeValid(const ProbeSample& p) {
    for (int c = 0; c < 3; ++c)
        if (!std::isfinite(p.upper[c]) || !std::isfinite(p.lower[c])) return false;
    return std::isfinite(p.skyUp) && std::isfinite(p.skyDown);
}
// World coordinate of node i as documented in terrain_gi.h: float o + i*d (y passes d = -dy).
float nodeCoord(float o, float d, uint32_t i) { return o + float(i) * d; }
// Distinct nodes must stay distinct and ordered in float: the spacing has to clear 4 ulp of the largest
// endpoint magnitude, and the far node must be finite.
bool axisResolvable(float o, float d, uint32_t n) {
    const float last = nodeCoord(o, d, n - 1);
    if (!std::isfinite(last)) return false;
    const float m = std::max(std::fabs(o), std::fabs(last));
    return std::fabs(d) >= 4 * (std::nextafter(m, INFINITY) - m);
}
bool gridValid(const ProbeGrid& g) {
    const auto positive = [](float v) { return std::isfinite(v) && v > 0; };
    if (g.nx < 2 || g.ny < 2 || g.nz < 1) return false;
    if (!positive(g.dx) || !positive(g.dy) || !positive(g.dh)) return false;
    if (!std::isfinite(g.x0) || !std::isfinite(g.y0) || !std::isfinite(g.h0)) return false;
    // Checked product: nx*ny cannot wrap uint64 and must already be within the cap, so *nz stays below 2^52.
    const uint64_t xy = uint64_t(g.nx) * g.ny;
    if (xy > kMaxProbes) return false;
    const uint64_t count = xy * g.nz;
    if (count > kMaxProbes || count != g.data.size()) return false;
    return axisResolvable(g.x0, g.dx, g.nx) && axisResolvable(g.y0, -g.dy, g.ny) && axisResolvable(g.h0, g.dh, g.nz);
}
// One axis: query v, node coordinate o + i*d (d signed), n nodes. A query equal to a node coordinate
// snaps to that node, so the exact-node copy does not depend on how (v - o) / d rounds; nothing else is
// snapped. Fades below node 0 only when fadeLow (over lowWidth spacings) and above the last node over
// highWidth spacings. Writes the base index, the fraction toward base + 1 and the axis fade weight.
bool axis(float v, float o, float d, uint32_t n, bool fadeLow, float lowWidth, float highWidth,
          uint32_t& base, float& frac, float& fade) {
    float t = (v - o) / d;
    if (!std::isfinite(t)) return false;
    const float r = std::nearbyint(t);
    if (r >= 0 && r <= float(n - 1) && v == nodeCoord(o, d, uint32_t(r))) t = r;
    const float top = float(n - 1);
    float outside = 0, width = 1;
    if (t < 0) { if (fadeLow) { outside = -t; width = lowWidth; } }
    else if (t > top) { outside = t - top; width = highWidth; }
    if (outside >= width) return false;
    fade = 1 - outside / width;
    const float c = std::clamp(t, 0.f, top);
    base = n == 1 ? 0 : std::min(uint32_t(c), n - 2);
    frac = n == 1 ? 0.f : c - float(base);
    return true;
}
} // namespace

namespace {
struct ProbeHeader {
    uint32_t magic = 0x31504754, version = 1; // TGP1
    uint64_t source;
    uint32_t nx, ny, nz;
    float x0, y0, dx, dy, h0, dh;
    uint32_t count;
    uint64_t payload;
};
static_assert(sizeof(ProbeHeader) == 64 && offsetof(ProbeHeader, payload) == 56);
static_assert(sizeof(ProbeSample) == 32);
uint64_t probeSourceHash(const Source& s) {
    // Hash explicit words, never Source's pointers or padding.
    const uint64_t words[]{hash(s.grid), hash(s.rgba), s.vertices,
        std::bit_cast<uint32_t>(s.halfMap), s.width, s.height,
        std::bit_cast<uint32_t>(s.atlasX), std::bit_cast<uint32_t>(s.atlasY),
        std::bit_cast<uint32_t>(s.atlasSpan)};
    return hash(std::span<const uint64_t>(words));
}
}

std::vector<uint8_t> writeProbeGridSidecar(const ProbeGrid& g, const Source& src) {
    if (!validSource(src) || !gridValid(g) || g.data.size() > (maxBytes - 64)/sizeof(ProbeSample))
        throw std::invalid_argument("invalid probe sidecar source, grid or size");
    ProbeHeader h{0x31504754, 1, probeSourceHash(src), g.nx, g.ny, g.nz,
        g.x0, g.y0, g.dx, g.dy, g.h0, g.dh, uint32_t(g.data.size()), hash(g.data)};
    std::vector<uint8_t> bytes(sizeof(h) + g.data.size_bytes());
    std::memcpy(bytes.data(), &h, sizeof(h));
    std::memcpy(bytes.data() + sizeof(h), g.data.data(), g.data.size_bytes());
    return bytes;
}

std::optional<ProbeGrid> readProbeGridSidecar(std::span<const uint8_t> bytes, const Source& src) {
    if (bytes.size() < 64 || bytes.size() > maxBytes || !validSource(src)) return std::nullopt;
    ProbeHeader h;
    std::memcpy(&h, bytes.data(), sizeof(h));
    if (h.magic != 0x31504754 || h.version != 1 || h.source != probeSourceHash(src) ||
        h.nx < 2 || h.ny < 2 || h.nz < 1) return std::nullopt;
    const uint64_t xy = uint64_t(h.nx)*h.ny;
    if (xy > kMaxProbes) return std::nullopt;
    const uint64_t count = xy*h.nz;
    if (count > kMaxProbes || count != h.count ||
        count > (maxBytes - 64)/sizeof(ProbeSample) ||
        bytes.size() != 64 + count*sizeof(ProbeSample) ||
        h.payload != hash(bytes.subspan(64))) return std::nullopt;
    auto data = std::make_shared<std::vector<ProbeSample>>(size_t(count));
    std::memcpy(data->data(), bytes.data() + 64, size_t(count)*sizeof(ProbeSample));
    ProbeGrid g{h.nx, h.ny, h.nz, h.x0, h.y0, h.dx, h.dy, h.h0, h.dh, *data, data};
    if (!gridValid(g)) return std::nullopt;
    return g;
}

std::optional<ProbeFill> sampleProbeGrid(const ProbeGrid& g, float x, float y, float height) {
    if (!gridValid(g) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(height)) return std::nullopt;
    uint32_t i0, j0, k0;
    float fx, fy, fz, wx, wy, wz;
    if (!axis(x, g.x0, g.dx, g.nx, true, .5f, .5f, i0, fx, wx) || !axis(y, g.y0, -g.dy, g.ny, true, .5f, .5f, j0, fy, wy) ||
        !axis(height, g.h0, g.dh, g.nz, false, 1.f, 1.f, k0, fz, wz)) return std::nullopt;
    const auto index = [&](uint32_t i, uint32_t j, uint32_t k) { return (size_t(k) * g.ny + j) * g.nx + i; };
    const float fade = wx * wy * wz;
    // Exactly on a node: copy it (bit-exact, keeps signed zero); an invalid node falls through to the
    // renormalised blend, where it and every zero-weight neighbour drop out.
    if ((fx == 0 || fx == 1) && (fy == 0 || fy == 1) && (fz == 0 || fz == 1)) {
        const ProbeSample& node = g.data[index(i0 + (fx == 1), j0 + (fy == 1), k0 + (fz == 1))];
        if (probeValid(node)) return ProbeFill{node, fade};
    }
    float acc[8]{}, total = 0;
    const int layers = g.nz == 1 ? 1 : 2;
    for (int dk = 0; dk < layers; ++dk)
        for (int dj = 0; dj < 2; ++dj)
            for (int di = 0; di < 2; ++di) {
                const float w = (di ? fx : 1 - fx) * (dj ? fy : 1 - fy) * (layers == 1 ? 1.f : dk ? fz : 1 - fz);
                if (w <= 0) continue;
                const ProbeSample& p = g.data[index(i0 + di, j0 + dj, k0 + dk)];
                if (!probeValid(p)) continue;
                const float v[8]{p.upper[0], p.upper[1], p.upper[2], p.lower[0], p.lower[1], p.lower[2], p.skyUp, p.skyDown};
                for (int c = 0; c < 8; ++c) acc[c] += w * v[c];
                total += w;
            }
    if (!(total > 0)) return std::nullopt;
    ProbeFill out{};
    for (int c = 0; c < 3; ++c) { out.s.upper[c] = acc[c] / total; out.s.lower[c] = acc[3 + c] / total; }
    out.s.skyUp = acc[6] / total;
    out.s.skyDown = acc[7] / total;
    out.weight = fade;
    return out;
}
} // namespace mc2terrain::gi
