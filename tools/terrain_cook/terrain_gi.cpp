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
        int x = int(o.x), y = int(o.y);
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
    if (side < 2 || side > 1024 || !rays || rays > 128 ||
        s.vertices < 2 || s.vertices > 4096 || s.grid.size() != size_t(s.vertices)*s.vertices ||
        !s.width || !s.height || s.width > 16384 || s.height > 16384 || s.rgba.size() != size_t(s.width)*s.height*4 ||
        !std::isfinite(s.atlasX) || !std::isfinite(s.atlasY) ||
        !(s.atlasSpan > 0 && std::isfinite(s.atlasSpan)) || s.halfMap != s.vertices*64.f ||
        !std::all_of(s.grid.begin(), s.grid.end(), [](float z){ return std::abs(z) < 1e7f; }))
        throw std::invalid_argument("invalid terrain GI source or sampling settings");
    const Terrain terrain{s, int(s.vertices)-1, *std::max_element(s.grid.begin(), s.grid.end())/128};
    std::vector<uint8_t> bytes(sizeof(Header) + side*side*8);
    for (uint32_t i = 0; i < side*side; ++i) {
        const float x = (i%side + .5f)*terrain.cells/side, y = (i/side + .5f)*terrain.cells/side;
        const float fx = x-int(x), fy = y-int(y);
        const Plane p = terrain.plane(int(x), int(y), fy > fx);
        constexpr Vec bias{0, 0, .0001f};
        const Vec o = Vec{x, y, p.z + fx*p.dx + fy*p.dy} + bias;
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
            if (!terrain.hit(q + bias, cosine(normal, u, random()*6.2831853f), unused, unusedNormal))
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
} // namespace mc2terrain::gi
