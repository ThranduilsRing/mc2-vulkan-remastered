#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace mc2::cliff {
// R6 is one provider asset. Never publish a hole, a shore or a subset of the
// chunks on a short read. The fixed layout also bounds allocations before IO.
// Mesh, chart and photo layers of the headland (58 MB); a list file (M1CL) adds 26 MB per further asset, 62 MB with a 4096 chart.
constexpr size_t maxBytes = 240u << 20;        // one asset
constexpr size_t maxListBytes = 1u << 30;       // a whole list file
constexpr uint32_t maxEntries = 16;             // a list's assets (the shader's cell mask has 16 bits)
inline const char* refused = "";                // why the last decode failed, for the load log
constexpr int width = 576, height = 384;
constexpr unsigned levels = 3, chunks = 12, meshes = chunks + 6;
constexpr size_t levelBytes(unsigned mip, unsigned layers = 2) {
    const unsigned blocks = std::max(1u, 512u >> mip);
    return layers * 16 * blocks * blocks; // BC7 layers, level-major
}
constexpr size_t chartBytes(unsigned layers) {
    size_t bytes = 0;
    for (unsigned i = 0; i <= 11; ++i) bytes += levelBytes(i, layers);
    return bytes;
}
constexpr size_t textureBytes = chartBytes(2);
// A further asset may carry a 4096 chart (2 layers, 13 mips, level-major). The array stays 2048 wide: the chart is cut into
// four pages (column + 2 x row), each a 2048 colour and normal pair; Extra::tiles then holds 8 layers.
constexpr size_t chart4kLevel(unsigned mip) { const size_t b = std::max(1u, 1024u >> mip); return 2 * 16 * b * b; }
constexpr size_t chart4kBytes() {
    size_t bytes = 0;
    for (unsigned i = 0; i <= 12; ++i) bytes += chart4kLevel(i);
    return bytes;
}
inline std::vector<uint8_t> chartPages(std::span<const uint8_t> full) {   // full.size() == chart4kBytes()
    std::vector<uint8_t> out(chartBytes(8));
    size_t from = 0, to = 0;
    for (unsigned m = 0; m <= 11; ++m) {
        const size_t wide = std::max(1u, 1024u >> m), side = std::max(1u, 512u >> m);   // blocks per row: chart, page
        for (size_t page = 0; page < 4; ++page)
            for (size_t layer = 0; layer < 2; ++layer)
                for (size_t row = 0; row < side; ++row, to += 16 * side) {   // from mip 10 the pages share the one block
                    const size_t x = wide > side ? (page & 1) * side : 0, y = wide > side ? (page >> 1) * side : 0;
                    std::memcpy(&out[to], &full[from + 16 * (layer * wide * wide + (y + row) * wide + x)], 16 * side);
                }
        from += chart4kLevel(m);
    }
    return out;
}
// An asset may also carry a chart of 8192 x 4096 as eight ready pages (column + 4 x row), level-major: chartBytes(16).
// Layers 2..8: the CC0 scan photos. A file that has them carries, in every wall vertex's pigment word, the photo UV (two
// UNORM14 over 0..4) and the photo code (0..5 scan layer, 6..8 tiling photo projected along x, y, z; 15 = none).
constexpr unsigned photoLayers = 9;
constexpr uint32_t noPhoto = 0xffffffffu;

struct Vertex {
    float x, y, z;
    uint32_t uv; // UNORM16 pair. Zero selects the shared block tile.
    float nx, ny, nz;
    uint32_t pigment;
};
struct Pose { float row[3][4]; };
static_assert(sizeof(Vertex) == 32 && sizeof(Pose) == 48);
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<Pose> instances;
};
// M1R7: every further cliff. Own bounds, draws (chunks and shared instanced blocks), footprint planes and chart; the rock and turf
// detail tiles stay the headland's. Planes are 3 x nx x ny floats: cut distance (>= 0 removes the old ground), blend distance from the inland
// border, render height (water and shadow map).
struct Part {
    Mesh mesh;                 // vertices / indices empty when `share` names an earlier part of this level
    int share = -1;
    float box[6]{};
};
struct Extra {
    float box[6]{}, param[16]{};   // x0, y0, 1/step, nx, ny, plane offset, top z, rim lo, rim hi, rim noise, join length, bridge
    std::array<std::vector<Part>, levels> lod;
    std::vector<float> planes;
    std::vector<uint8_t> tiles;
};
struct Asset {
    mutable std::atomic<bool> drawable = false;
    unsigned drop = 0;
    bool replaced() const;   // the first further asset stands in for the headland (param 15 = its exposure): no rectangle, no asset 0 draws
    std::vector<std::shared_ptr<const Extra>> extra;
    std::vector<float> table;      // [n][16 x n params][planes...]: follows the headland surface in the height buffer
    std::vector<float> trueWeight; // trueGroundWeight(extra): empty without further cliffs
    std::array<std::array<Mesh, meshes>, levels> lod;
    std::vector<float> surface;
    std::vector<uint8_t> tiles;
    unsigned layers = 2;   // 2 = pigment + normal; 3 adds the finished colour (cliff shader variants V4 / V5)
};

inline uint32_t checksum(std::span<const uint8_t> bytes) {
    uint32_t sum = 2166136261u;
    for (auto b : bytes) sum = (sum ^ b) * 16777619u;
    return sum;
}

inline bool valid(const Vertex& v, bool wall) {
    const float n = v.nx*v.nx + v.ny*v.ny + v.nz*v.nz;
    if (!(n > 0.98f && n < 1.02f)) return false;
    if (wall && (!(v.uv & 65535) || (v.uv >> 16) >= 49152)) return false;
    if (!wall) return v.uv == 0 && std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}) <= 4 &&
                      std::isfinite(v.x + v.y + v.z);
    return v.x >= -850 && v.x <= 720 && v.y >= 240 && v.y <= 1420 && v.z >= -300 && v.z <= 750;
}

inline bool valid(const Pose& p, bool wall) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) {
            if (wall && p.row[i][j] != float(i == j)) return false;
            if (!(std::abs(p.row[i][j]) <= (j == 3 ? 1500.f : 100.f))) return false;
        }
    const auto& [a,b,c] = p.row;
    const float det = a[0]*(b[1]*c[2]-b[2]*c[1]) - a[1]*(b[0]*c[2]-b[2]*c[0]) + a[2]*(b[0]*c[1]-b[1]*c[0]);
    return det > 0.0001f && a[3] >= -720 && a[3] <= 600 && b[3] >= (wall ? 0 : 350) &&
           b[3] <= 1280 && c[3] >= 0 && c[3] <= 750;
}

inline std::nullptr_t refuse(const char* why) { refused = why; return nullptr; }
// Finite and within +-limit (NaN fails the comparison).
inline bool bounded(std::span<const float> v, float limit = 1e5f) {
    return std::all_of(v.begin(), v.end(), [limit](float x) { return std::abs(x) <= limit; });
}
inline bool orderedBox(const float (&b)[6]) { return bounded(b) && b[0] <= b[3] && b[1] <= b[4] && b[2] <= b[5]; }
// Every BC7 block names its mode in the first byte; 0 is reserved.
inline bool blocksValid(std::span<const uint8_t> t) {
    for (size_t i = 0; i < t.size(); i += 16) if (!t[i]) return false;
    return true;
}
// The grid (params 0..4) must be whole numbers where the shader indexes with them, and lie on the map (the cell mask covers it).
inline bool validParams(const float (&p)[16]) {
    if (!bounded(p) || !(p[2] > 0.f && p[2] <= 16.f)) return false;
    for (int i = 3; i <= 4; ++i) if (!(p[i] >= 2.f && p[i] <= 2048.f && p[i] == std::floor(p[i]))) return false;
    return p[0] >= -6400.f && p[1] >= -6400.f && p[0] + (p[3] - 1) / p[2] <= 6400.f && p[1] + (p[4] - 1) / p[2] <= 6400.f;
}

inline std::shared_ptr<const Extra> decodeExtra(std::span<const uint8_t> data) {
    if (data.size() > maxBytes || data.size() < 8 || std::memcmp(data.data(), "M1R7", 4)) return refuse("entry is not a cliff of at most 240 MB");
    uint32_t sum;
    std::memcpy(&sum, data.data()+4, 4);
    data = data.subspan(8);
    if (checksum(data) != sum) return refuse("entry checksum");
    const auto take = [&](void* out, size_t bytes) {
        if (bytes > data.size()) return false;
        std::memcpy(out, data.data(), bytes);
        data = data.subspan(bytes);
        return true;
    };
    const auto vec = [&]<class T>(std::vector<T>& out, size_t count) {
        if (count > data.size()/sizeof(T)) return false;
        out.resize(count);
        return take(out.data(), count*sizeof(T));
    };
    auto e = std::make_shared<Extra>();
    if (!take(e->box, sizeof(e->box)) || !take(e->param, sizeof(e->param))) return refuse("entry cut short");
    if (!orderedBox(e->box) || !validParams(e->param)) return refuse("entry box or grid numbers");
    for (unsigned l = 0; l < levels; ++l) {
        uint32_t parts;
        if (!take(&parts, 4) || !parts || parts > 4096) return refuse("a level without mesh, or too many parts");
        e->lod[l].resize(parts);
        for (unsigned k = 0; k < parts; ++k) {
            Part& p = e->lod[l][k];
            uint32_t head[4];
            if (!take(head, sizeof(head)) || !take(p.box, sizeof(p.box))) return refuse("entry cut short");
            const auto [nv, ni, np, share] = head;
            if (nv < 3 || nv > 65535 || !ni || ni%3 || ni > 600000 || !np || np > 4096 || !orderedBox(p.box)) return refuse("part counts or box");
            if (share != ~0u) {
                if (share >= k || e->lod[l][share].share >= 0 || e->lod[l][share].mesh.vertices.size() != nv ||
                    e->lod[l][share].mesh.indices.size() != ni) return refuse("part shares a wrong part");
                p.share = static_cast<int>(share);
            } else {
                if (!vec(p.mesh.vertices, nv) || !vec(p.mesh.indices, ni)) return refuse("entry cut short");
                for (auto i : p.mesh.indices) if (i >= nv) return refuse("index past the vertices");
                for (const auto& v : p.mesh.vertices)
                    if (!bounded(std::array{v.x, v.y, v.z, v.nx, v.ny, v.nz})) return refuse("vertex numbers");
            }
            if (!vec(p.mesh.instances, np)) return refuse("entry cut short");
            for (const Pose& q : p.mesh.instances) if (!bounded(std::span(&q.row[0][0], 12))) return refuse("pose numbers");
        }
    }
    const size_t cells = size_t(e->param[3]) * size_t(e->param[4]);
    if (!vec(e->planes, 3*cells) || !bounded(e->planes, 1e7f)) return refuse("footprint planes");
    if (data.size() == chart4kBytes()) e->tiles = chartPages(data);
    else if (data.size() == chartBytes(16)) { if (!vec(e->tiles, chartBytes(16))) return {}; }
    else if (data.size() != chartBytes(2) || !vec(e->tiles, chartBytes(2))) return refuse("chart size does not fit the file");
    if (!blocksValid(e->tiles)) return refuse("reserved BC7 block in a chart");
    return e;
}

inline bool Asset::replaced() const { return !extra.empty() && extra.front()->param[15] > .5f; }

inline std::shared_ptr<Asset> decodeOne(std::span<const uint8_t> data);

// Which further cliffs' grids reach into each cell of a 32-unit raster over the map (bit k = further asset k): the ground, depth
// and water shaders look at those only, so a cliff somewhere else costs a pixel nothing. It follows the table's parameters;
// shader (terrain/cliff_assets.slang) and these constants must agree.
constexpr int nearSide = 401;
constexpr float nearStep = 32.f, nearOrigin = -6400.f;
inline std::vector<float> cellMask(const std::vector<std::shared_ptr<const Extra>>& extra) {
    std::vector<float> out(size_t(nearSide) * nearSide);
    const auto cell = [](float w) { return std::clamp(int(std::floor((w - nearOrigin) / nearStep)), 0, nearSide - 1); };
    for (size_t k = 0; k < extra.size(); ++k) {
        const auto& p = extra[k]->param;
        for (int y = cell(p[1]); y <= cell(p[1] + (p[4] - 1) / p[2]); ++y)
            for (int x = cell(p[0]); x <= cell(p[0] + (p[3] - 1) / p[2]); ++x)
                out[size_t(y) * nearSide + x] += float(1u << k);
    }
    return out;
}
// Behind a loaded cliff the drawn ground keeps its TRUE height. The ground smoothing (cliffVisualHeight) rounds a steep
// brow off by up to 16 m, and the new rock is built against the true heights, so its rim would stand free. This is the one
// rule; the ground mesh, fragment normals, sun and shadow bakes all go through trueGround().
// Weight of the true height on mc2_01's fine height grid (397 samples, 32 units, row 0 north): 1 up to trueFull from a
// further cliff's footprint (cut distance >= 0), 0 from trueNone.
constexpr int fineSide = 397;
constexpr float trueFull = 64.f, trueNone = 144.f;   // world units, 5 a metre
inline std::vector<float> trueGroundWeight(const std::vector<std::shared_ptr<const Extra>>& extra) {
    if (extra.empty()) return {};
    std::vector<uint8_t> cut(size_t(fineSide) * fineSide);
    for (const auto& e : extra) {
        const float x0 = e->param[0], y0 = e->param[1], inv = e->param[2];
        const int nx = int(e->param[3]), ny = int(e->param[4]);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                if (!(e->planes[size_t(j) * nx + i] >= 0.f)) continue;
                const int x = int(std::lround((x0 + i / inv + 6400.f) / 32.f)), y = int(std::lround((6400.f - y0 - j / inv) / 32.f));
                if (x >= 0 && y >= 0 && x < fineSide && y < fineSide) cut[size_t(y) * fineSide + x] = 1;
            }
    }
    std::vector<float> out(cut.size());
    const int reach = int(trueNone / 32.f) + 1;
    for (int y = 0; y < fineSide; ++y)
        for (int x = 0; x < fineSide; ++x) {
            if (!cut[size_t(y) * fineSide + x]) continue;
            for (int v = std::max(0, y - reach); v <= std::min(fineSide - 1, y + reach); ++v)
                for (int u = std::max(0, x - reach); u <= std::min(fineSide - 1, x + reach); ++u) {
                    const float t = std::clamp((trueNone - 32.f * std::hypot(float(u - x), float(v - y))) / (trueNone - trueFull), 0.f, 1.f);
                    float& w = out[size_t(v) * fineSide + u];
                    w = std::max(w, t * t * (3.f - 2.f * t));
                }
        }
    return out;
}
// `drawn` = the smoothed height of the fine sample (x, y), `raw` = its true height. Without a cliff: `drawn`, bit for bit.
inline float trueGround(const Asset* asset, int x, int y, int side, float drawn, float raw) {
    if (!asset || side != fineSide || asset->trueWeight.empty()) return drawn;
    const float w = asset->trueWeight[size_t(std::clamp(y, 0, side - 1)) * side + std::clamp(x, 0, side - 1)];
    return w > 0.f ? drawn + w * (raw - drawn) : drawn;
}
// One M1R6 file, or a list: "M1CL", count, then (size, file) per asset. A bad entry refuses the whole list.
inline std::shared_ptr<Asset> decode(std::span<const uint8_t> data) {
    if (data.size() < 8 || std::memcmp(data.data(), "M1CL", 4)) return decodeOne(data);
    if (data.size() > maxListBytes) return refuse("list file over 1 GB");
    uint32_t count, size;
    std::memcpy(&count, data.data()+4, 4);
    data = data.subspan(8);
    std::shared_ptr<Asset> head;
    std::vector<std::shared_ptr<const Extra>> extra;
    if (!count || count > maxEntries) return refuse("list of 0 or more than 16 entries");
    for (uint32_t i = 0; i < count; ++i) {
        if (data.size() < 4) return refuse("list cut short");
        std::memcpy(&size, data.data(), 4);
        data = data.subspan(4);
        if (size > data.size()) return refuse("entry longer than the file");
        if (!i) head = decodeOne(data.first(size));
        else if (auto e = decodeExtra(data.first(size))) extra.push_back(std::move(e));
        if (!head || extra.size() != i) return {};
        data = data.subspan(size);
    }
    // The further assets' chart layers sit behind the headland's chart and scan photos, so the headland must carry all of them.
    if (head->layers != photoLayers || !data.empty()) return refuse("list head without the photo layers, or bytes after the list");
    auto all = std::move(head);
    all->extra = std::move(extra);
    all->trueWeight = trueGroundWeight(all->extra);
    const size_t n = all->extra.size();
    all->table.assign(1 + 16*n, 0.f);
    all->table[0] = static_cast<float>(n);
    size_t layer = 0;   // in the further assets' own chart array
    for (size_t k = 0; k < n; ++k) {
        const auto& e = *all->extra[k];
        std::copy_n(e.param, 16, all->table.begin() + 1 + 16*k);
        const size_t pages = e.tiles.size() / chartBytes(2);   // 12 = its first array layer, 13 = pages per side
        all->table[1 + 16*k + 12] = static_cast<float>(layer);
        all->table[1 + 16*k + 13] = pages == 8 ? 4.f : pages == 4 ? 2.f : 1.f;   // pages per row
        layer += 2 * pages;
        all->table[1 + 16*k + 5] = static_cast<float>(all->table.size());
        all->table.insert(all->table.end(), e.planes.begin(), e.planes.end());
    }
    // The cell mask sits right behind the parameters, so the planes move up behind it.
    const auto mask = cellMask(all->extra);
    all->table.insert(all->table.begin() + 1 + 16*n, mask.begin(), mask.end());
    for (size_t k = 0; k < n; ++k) all->table[1 + 16*k + 5] += static_cast<float>(mask.size());
    if (all->table.size() >= (1u << 24)) return refuse("footprint planes past the table's exact offsets");
    return all;
}

inline std::shared_ptr<Asset> decodeOne(std::span<const uint8_t> data) {
    refused = "headland file (magic, size, checksum or contents)";
    if (data.size() > maxBytes || data.size() < 8 || std::memcmp(data.data(), "M1R6", 4)) return {};   // R6 = R5 plus sky openness and sun visibility baked into the chart alphas; an R5 file is refused (old ground)
    uint32_t sum;
    std::memcpy(&sum, data.data()+4, 4);
    data = data.subspan(8);
    if (checksum(data) != sum) return {};
    const auto take = [&]<class T>(std::vector<T>& out, size_t count) {
        if (count > data.size()/sizeof(T)) return false;
        out.resize(count);
        std::memcpy(out.data(), data.data(), count*sizeof(T));
        data = data.subspan(count*sizeof(T));
        return true;
    };
    auto asset = std::make_shared<Asset>();
    constexpr unsigned copies[] = {346,534,295,3,58,24};
    constexpr unsigned budget[] = {151000,46000,13000};
    for (unsigned l = 0; l < levels; ++l) {
        unsigned remaining = budget[l];
        for (unsigned k = 0; k < meshes; ++k) {
            auto& m = asset->lod[l][k];
            const bool wall = k < chunks;
            uint32_t counts[3];
            if (data.size() < sizeof(counts)) return {};
            std::memcpy(counts, data.data(), sizeof(counts));
            data = data.subspan(sizeof(counts));
            const auto [nv,ni,np] = counts;
            const unsigned limit = wall ? remaining : (k < chunks+3 ? 80u : 2000u);
            if (nv < 3 || nv > 65535 || !ni || ni%3 || ni/3 > limit ||
                np != (wall ? 1u : copies[k-chunks])) return {};
            if (wall) remaining -= ni/3;
            if (!take(m.vertices,nv) || !take(m.indices,ni) || !take(m.instances,np)) return {};
            for (const auto& v : m.vertices) if (!valid(v,wall)) return {};
            for (auto i : m.indices) if (i >= nv) return {};
            for (const auto& p : m.instances) if (!valid(p,wall)) return {};
            if (l && std::memcmp(m.instances.data(), asset->lod[0][k].instances.data(), np*sizeof(Pose))) return {};
        }
    }
    if (!take(asset->surface,width*height)) return {};
    if (data.size() == chartBytes(3)) asset->layers = 3;
    if (data.size() == chartBytes(photoLayers)) asset->layers = photoLayers;
    else for (auto& lod : asset->lod) for (unsigned k = 0; k < chunks; ++k) for (auto& v : lod[k].vertices) v.pigment = noPhoto;
    const size_t bytes = chartBytes(asset->layers);
    if (!take(asset->tiles,bytes) || !data.empty()) return {};
    for (float z : asset->surface) if (!(z >= -300 && z <= 800)) return {};
    if (!blocksValid(asset->tiles)) return {};
    asset->table = {0.f};
    return asset;
}

// Only render consumers may see these heights. One coherent LOD across all
// chunks keeps the simplified borders coincident even on a grazing view.
// A worker can still be consuming the last mission while the next loads.
// A mutex, not std::atomic<shared_ptr>: Apple's libc++ lacks that specialization.
class CurrentAsset {
    mutable std::mutex m;
    std::shared_ptr<const Asset> p;
public:
    std::shared_ptr<const Asset> load() const {
        std::lock_guard lock(m);
        return p;
    }
    void store(std::shared_ptr<const Asset> next) {
        {
            std::lock_guard lock(m);
            p.swap(next);
        }
        // next now holds the old asset (up to 240 MB) and frees it outside the lock.
    }
};
inline CurrentAsset current;
inline std::shared_ptr<const Asset> drawnAsset() {
    auto asset = current.load();
    return asset && asset->drawable.load() ? asset : nullptr;
}
inline unsigned level(float dx, float dy, float dz) {
    const float d2 = dx*dx + dy*dy + dz*dz;
    return d2 < 1250.f*1250 ? 0 : d2 < 2250.f*2250 ? 1 : 2;
}
inline void shadowHeights(std::span<float> dst, int side, const Asset* asset) {
    if (!asset || (side != 397 && side != 100) || dst.size() < size_t(side)*side) return;
    const int step = side == 397 ? 32 : 128;
    for (const auto& e : asset->extra) {
        const float x0 = e->param[0], y0 = e->param[1], inv = e->param[2];
        const int nx = int(e->param[3]), ny = int(e->param[4]);
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const int i = int(std::floor((x*step-6400 - x0)*inv + .5f)), j = int(std::floor((6400-y*step - y0)*inv + .5f));
                if (i >= 0 && j >= 0 && i < nx && j < ny && e->planes[j*nx+i] >= 0) dst[y*side+x] = e->planes[2*nx*ny + j*nx+i];
            }
    }
    for (int y = 0; y < side && !asset->replaced(); ++y) {
        const int wy = 6400-y*step;
        if (wy < 370 || wy > 1280) continue;
        for (int x = 0; x < side; ++x) {
            const int wx = x*step-6400;
            if (wx < -720 || wx > 600) continue;
            const int i = (2*(wx+760)+2)/5, j = (2*(wy-340)+2)/5;
            dst[y*side+x] = asset->surface[j*width+i];
        }
    }
}
} // namespace mc2::cliff
