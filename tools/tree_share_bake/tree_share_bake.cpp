// tree_share_bake: CPU bake of the stored tree share (the file the player loads, tree_share_<key>.tsz). TOOL ONLY, never shipped.
// Embree 4 (Apache-2.0, https://github.com/RenderKit/embree) traces the same rays as shaders/vulkan/rt_terrain_sun_bake.comp.slang:
// per 2.5 wu cell 32 rays over the sun disc (alpha-tested leaves), and 1.25 wu fine cells for the blocks that are partly shaded.
// Input: the scene dump the game writes with MC2_TREE_SCENE_DUMP=1 (GameOS/gameos/vk_rt_scene.cpp dumpTreeScene).
// usage: tree_share_bake <scene_dump.bin> <out.tsz> <key hex> [chunk|all] [threads] [affinity mask hex]
#define NOMINMAX
#include <embree4/rtcore.h>
#include <zlib.h>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

struct V3 { float x, y, z; };
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static V3 normalize(V3 a) { const float l = std::sqrt(dot(a, a)); return a * (1.0f / l); }

struct Geo { int32_t plane; uint32_t flags; float cut, uvx, uvy, canopy[3]; std::vector<float> tri; };   // tri: 15 floats (x y z u v) x3 per triangle
struct Type { uint32_t first; std::vector<Geo> geos; float bmin[3], bmax[3]; };
struct Inst { float m[12]; int type; float bmin[3], bmax[3]; };
struct Plane { uint32_t w, h; std::vector<uint8_t> a; };

static int32_t mapSide; static float halfMap, sunIn[4], swayT, treeTopZ; static uint32_t r100, tetSlots;
static std::vector<float> heights; static std::vector<Plane> planes; static std::vector<Type> types; static std::vector<Inst> insts;
static float sunDir[3], tanR, minGround = 1e9f;
constexpr uint32_t kCells = 1024, kBlocks = 128 * 128, kChunkQuads = 20;
constexpr float kChunkWorld = 2560.0f, kTexel = 2.5f;

static bool load(const char* path) {
    FILE* f = std::fopen(path, "rb"); if (!f) return false;
    auto r32 = [&]() { uint32_t v = 0; if (std::fread(&v, 4, 1, f) != 1) std::exit(3); return v; };
    auto rf = [&]() { float v; uint32_t u = r32(); std::memcpy(&v, &u, 4); return v; };
    char mg[4]; if (std::fread(mg, 4, 1, f) != 1 || std::memcmp(mg, "TSD1", 4)) return false;
    mapSide = static_cast<int32_t>(r32()); halfMap = rf(); for (float& s : sunIn) s = rf();
    r100 = r32(); swayT = rf(); treeTopZ = rf(); tetSlots = r32();
    heights.resize(static_cast<size_t>(mapSide) * mapSide);
    if (std::fread(heights.data(), 4, heights.size(), f) != heights.size()) return false;
    planes.resize(r32());
    for (auto& p : planes) { p.w = r32(); p.h = r32(); p.a.resize(static_cast<size_t>(p.w) * p.h); if (std::fread(p.a.data(), 1, p.a.size(), f) != p.a.size()) return false; }
    types.resize(r32());
    for (auto& t : types) {
        t.first = r32(); t.geos.resize(r32());
        for (int i = 0; i < 3; ++i) { t.bmin[i] = 1e30f; t.bmax[i] = -1e30f; }
        for (auto& g : t.geos) {
            g.plane = static_cast<int32_t>(r32()); g.flags = r32(); g.cut = rf(); g.uvx = rf(); g.uvy = rf();
            for (float& c : g.canopy) c = rf();
            g.tri.resize(static_cast<size_t>(r32()) * 15);
            if (std::fread(g.tri.data(), 4, g.tri.size(), f) != g.tri.size()) return false;
            for (size_t i = 0; i < g.tri.size(); i += 5) for (int k = 0; k < 3; ++k) { t.bmin[k] = std::min(t.bmin[k], g.tri[i + k]); t.bmax[k] = std::max(t.bmax[k], g.tri[i + k]); }
        }
    }
    insts.resize(r32());
    for (auto& in : insts) {
        for (float& m : in.m) m = rf();
        const uint32_t rowBase = r32(); in.type = -1;
        for (size_t t = 0; t < types.size(); ++t) if (types[t].first == rowBase) in.type = static_cast<int>(t);
        if (in.type < 0) return false;
        const Type& t = types[in.type];
        for (int k = 0; k < 3; ++k) { in.bmin[k] = 1e30f; in.bmax[k] = -1e30f; }
        for (int c = 0; c < 8; ++c) {
            const float px = (c & 1) ? t.bmax[0] : t.bmin[0], py = (c & 2) ? t.bmax[1] : t.bmin[1], pz = (c & 4) ? t.bmax[2] : t.bmin[2];
            for (int k = 0; k < 3; ++k) { const float w = in.m[4 * k] * px + in.m[4 * k + 1] * py + in.m[4 * k + 2] * pz + in.m[4 * k + 3]; in.bmin[k] = std::min(in.bmin[k], w); in.bmax[k] = std::max(in.bmax[k], w); }
        }
    }
    std::fclose(f);
    return true;
}

// ---- the shader's terrain functions ----
static float H(int x, int y) { return heights[static_cast<size_t>(x) + static_cast<size_t>(mapSide) * y]; }
static float receiverHeight(float gx, float gy) {
    const float lim = static_cast<float>(mapSide - 1);
    const float px = std::min(std::max(gx, 0.0f), lim), py = std::min(std::max(gy, 0.0f), lim);
    const int ax = static_cast<int>(px), ay = static_cast<int>(py), bx = std::min(ax + 1, mapSide - 1), by = std::min(ay + 1, mapSide - 1);
    const float fx = px - std::floor(px), fy = py - std::floor(py);
    const float h0 = H(ax, ay), h1 = H(bx, ay), h2 = H(ax, by), h3 = H(bx, by);
    return h0 + (h1 - h0) * std::max(fx - fy, 0.0f) + (h2 - h0) * std::max(fy - fx, 0.0f) + (h3 - h0) * std::min(fx, fy);
}
static V3 discDir(int k, int K) {
    const V3 sun{sunDir[0], sunDir[1], sunDir[2]};
    const V3 t = normalize(cross(sun, std::fabs(sun.z) < 0.99f ? V3{0, 0, 1} : V3{1, 0, 0}));
    const V3 b = cross(sun, t);
    const float r = std::sqrt((static_cast<float>(k) + 0.5f) / static_cast<float>(K)) * tanR, a = static_cast<float>(k) * 2.39996323f;
    return normalize(sun + (t * std::cos(a) + b * std::sin(a)) * r);
}
static float frac(float v) { return v - std::floor(v); }

// ---- scene of one chunk ----
struct Cutout { std::vector<uint32_t> geo; std::vector<float> uv; std::vector<const Geo*> geoPtr; };   // per triangle: geometry index, 6 uv floats
struct ChunkScene {
    RTCScene scene = nullptr; Cutout cut; std::vector<float> vo, vc; std::vector<uint32_t> io, ic; uint64_t tris = 0;
};
static RTCDevice dev;
static bool gNoAlpha = false;   // TSB_NOALPHA=1: every leaf triangle opaque (diagnosis only)
static float alphaAt(const Plane& p, float s, float t) {
    const float u = s * static_cast<float>(p.w) - 0.5f, v = t * static_cast<float>(p.h) - 0.5f;
    const float fu = std::floor(u), fv = std::floor(v);
    auto at = [&](int x, int y) { x = std::min(std::max(x, 0), static_cast<int>(p.w) - 1); y = std::min(std::max(y, 0), static_cast<int>(p.h) - 1); return p.a[static_cast<size_t>(y) * p.w + x] * (1.0f / 255.0f); };
    const float wu = u - fu, wv = v - fv; const int x = static_cast<int>(fu), y = static_cast<int>(fv);
    return (at(x, y) * (1 - wu) + at(x + 1, y) * wu) * (1 - wv) + (at(x, y + 1) * (1 - wu) + at(x + 1, y + 1) * wu) * wv;
}
static void cutoutFilter(const RTCFilterFunctionNArguments* args) {
    if (args->N != 1 || args->valid[0] == 0) return;
    const Cutout* c = static_cast<const Cutout*>(args->geometryUserPtr);
    const RTCHit* h = reinterpret_cast<const RTCHit*>(args->hit);
    const uint32_t id = h->primID; const Geo& g = *c->geoPtr[c->geo[id]];
    if (g.plane < 0 || gNoAlpha) return;
    const float* uv = &c->uv[6 * static_cast<size_t>(id)];
    const float b0 = 1.0f - h->u - h->v;
    const float u = uv[0] * b0 + uv[2] * h->u + uv[4] * h->v, v = uv[1] * b0 + uv[3] * h->u + uv[5] * h->v;
    const float a = alphaAt(planes[g.plane], frac(u) * g.uvx, frac(v) * g.uvy);
    if (!(a >= g.cut)) args->valid[0] = 0;   // the leaf is a hole here: the ray passes
}

static void buildScene(ChunkScene& cs, const std::vector<int>& use) {
    cs.cut.geoPtr.clear();
    std::vector<uint32_t> geoBase;   // per type: index of its first Geo in geoPtr
    geoBase.assign(types.size(), ~0u);
    for (int ii : use) {
        const Inst& in = insts[ii]; const Type& t = types[in.type];
        if (geoBase[in.type] == ~0u) { geoBase[in.type] = static_cast<uint32_t>(cs.cut.geoPtr.size()); for (const Geo& g : t.geos) cs.cut.geoPtr.push_back(&g); }
        for (size_t gi = 0; gi < t.geos.size(); ++gi) {
            const Geo& g = t.geos[gi];
            const bool cutout = (g.flags & 2u) != 0 && g.plane >= 0;
            const bool sway = g.canopy[1] > 0.0f;
            const size_t n = g.tri.size() / 15;
            for (size_t k = 0; k < n; ++k) {
                for (int j = 0; j < 3; ++j) {
                    const float* p = &g.tri[15 * k + 5 * j];
                    float w[3];
                    for (int r = 0; r < 3; ++r) w[r] = in.m[4 * r] * p[0] + in.m[4 * r + 1] * p[1] + in.m[4 * r + 2] * p[2] + in.m[4 * r + 3];
                    if (sway) {
                        const float h = std::min(std::max(0.5f + (g.canopy[2] > 0 ? 1.0f : (g.canopy[2] < 0 ? -1.0f : 0.0f)) * (p[1] - g.canopy[0]) / (2.0f * std::fabs(g.canopy[2])), 0.0f), 1.0f);
                        const float phase = swayT * 1.3f + w[0] * 0.017f + w[1] * 0.023f;
                        const float amp = std::sin(phase) * h * h * std::min(g.canopy[1] * 0.025f, 1.5f);
                        w[0] += amp; w[1] += 0.6f * amp;
                    }
                    auto& vv = cutout ? cs.vc : cs.vo;
                    vv.push_back(w[0]); vv.push_back(w[1]); vv.push_back(w[2]); vv.push_back(0.0f);
                }
                if (cutout) {
                    const uint32_t id = static_cast<uint32_t>(cs.ic.size() / 3);
                    cs.ic.push_back(id * 3); cs.ic.push_back(id * 3 + 1); cs.ic.push_back(id * 3 + 2);
                    cs.cut.geo.push_back(geoBase[in.type] + static_cast<uint32_t>(gi));
                    for (int j = 0; j < 3; ++j) { cs.cut.uv.push_back(g.tri[15 * k + 5 * j + 3]); cs.cut.uv.push_back(g.tri[15 * k + 5 * j + 4]); }
                } else {
                    const uint32_t id = static_cast<uint32_t>(cs.io.size() / 3);
                    cs.io.push_back(id * 3); cs.io.push_back(id * 3 + 1); cs.io.push_back(id * 3 + 2);
                }
            }
        }
    }
    cs.tris = cs.io.size() / 3 + cs.ic.size() / 3;
    cs.scene = rtcNewScene(dev);
    rtcSetSceneBuildQuality(cs.scene, RTC_BUILD_QUALITY_MEDIUM);
    auto add = [&](std::vector<float>& v, std::vector<uint32_t>& ix, bool filter) {
        if (ix.empty()) return;
        RTCGeometry g = rtcNewGeometry(dev, RTC_GEOMETRY_TYPE_TRIANGLE);
        rtcSetSharedGeometryBuffer(g, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3, v.data(), 0, 16, v.size() / 4);
        rtcSetSharedGeometryBuffer(g, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3, ix.data(), 0, 12, ix.size() / 3);
        if (filter) { rtcSetGeometryUserData(g, &cs.cut); rtcSetGeometryOccludedFilterFunction(g, cutoutFilter); rtcSetGeometryIntersectFilterFunction(g, cutoutFilter); }
        rtcCommitGeometry(g); rtcAttachGeometry(cs.scene, g); rtcReleaseGeometry(g);
    };
    if (!cs.vo.empty()) cs.vo.insert(cs.vo.end(), 4, 0.0f);   // Embree reads one float past the last vertex
    if (!cs.vc.empty()) cs.vc.insert(cs.vc.end(), 4, 0.0f);
    add(cs.vo, cs.io, false); add(cs.vc, cs.ic, true);
    rtcCommitScene(cs.scene);
}
static void freeScene(ChunkScene& cs) { if (cs.scene) rtcReleaseScene(cs.scene); cs = ChunkScene(); }

static std::atomic<uint64_t> gRays{0};
// One visibility ray of the shader's treeCoverage: 1 when the sun is seen.
static float treeRay(RTCScene scene, float gx, float gy, float cellWu, int k, int Ktot, V3 normal, float span) {
    const float offx = (frac(0.5f + static_cast<float>(k) * 0.7548776662f) - 0.5f) * cellWu, offy = (frac(0.5f + static_cast<float>(k) * 0.5698402909f) - 0.5f) * cellWu;
    const V3 d = discDir(k, Ktot);
    const float g2x = gx + offx / 128.0f, g2y = gy + offy / 128.0f;
    const V3 o = V3{(g2x * 128.0f - halfMap) * 1.0f, (g2y * 128.0f - halfMap) * -1.0f, receiverHeight(g2x, g2y)} + normal * 0.5f;
    float rayEnd = std::max(512.0f, 2.0f * span / std::max(std::sqrt(d.x * d.x + d.y * d.y), 0.01f));
    if (d.z > 0.01f) rayEnd = std::min(rayEnd, std::max(0.5f, (treeTopZ + 1.0f - o.z) / d.z));
    RTCRay ray{}; ray.org_x = o.x; ray.org_y = o.y; ray.org_z = o.z; ray.dir_x = d.x; ray.dir_y = d.y; ray.dir_z = d.z;
    ray.tnear = 0.5f; ray.tfar = rayEnd; ray.mask = 0xFFFFFFFFu; ray.flags = 0;
    RTCOccludedArguments a; rtcInitOccludedArguments(&a);
    rtcOccluded1(scene, &ray, &a);
    gRays.fetch_add(1, std::memory_order_relaxed);
    return ray.tfar < 0.0f ? 0.0f : 1.0f;
}
static V3 cellNormal(float gx, float gy) {
    const float dhx = receiverHeight(gx + 0.125f, gy) - receiverHeight(gx - 0.125f, gy), dhy = receiverHeight(gx, gy + 0.125f) - receiverHeight(gx, gy - 0.125f);
    return normalize(V3{-dhx, dhy, 32.0f});
}
static uint8_t cellByte(RTCScene scene, float gx, float gy, float cellWu, int Ktot, float span) {
    const V3 n = cellNormal(gx, gy);
    uint32_t sum = 0;
    for (int k = 0; k < Ktot; ++k) sum += static_cast<uint32_t>(treeRay(scene, gx, gy, cellWu, k, Ktot, n, span) * 256.0f + 0.5f);
    const float v = std::min(std::max(static_cast<float>(sum) / (256.0f * static_cast<float>(Ktot)), 0.0f), 1.0f);
    return static_cast<uint8_t>(v * 255.0f + 0.5f);
}
template <class F> static void parallelFor(size_t n, int threads, F f) {
    std::atomic<size_t> next{0};
    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t) ts.emplace_back([&] { for (size_t i; (i = next.fetch_add(1)) < n;) f(i); });
    for (auto& t : ts) t.join();
}

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: tree_share_bake <scene_dump.bin> <out.tsz> <key hex> [chunk|all] [threads] [affinity hex]\n"); return 2; }
    const uint64_t key = std::strtoull(argv[3], nullptr, 16);
    const int only = argc > 4 && std::strcmp(argv[4], "all") ? std::atoi(argv[4]) : -1;
    const int threads = argc > 5 ? std::atoi(argv[5]) : 16;
    const uint64_t aff = argc > 6 ? std::strtoull(argv[6], nullptr, 16) : 0x00FFFF00ull;   // CPUs 8..23: off the game cores (0-3) and the build-reserved ones
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    SetProcessAffinityMask(GetCurrentProcess(), static_cast<DWORD_PTR>(aff));
    const auto t0 = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    if (!load(argv[1])) { std::fprintf(stderr, "scene dump unreadable\n"); return 3; }
    gNoAlpha = std::getenv("TSB_NOALPHA") != nullptr;
    swayT = 0.0f;   // trees at rest: the same file on every run (the game's clock is not baked in); TSB_SWAY=seconds only for experiments
    if (const char* sw = std::getenv("TSB_SWAY")) swayT = static_cast<float>(std::atof(sw));
    for (float h : heights) minGround = std::min(minGround, h);
    const float sl = std::sqrt(sunIn[0] * sunIn[0] + sunIn[1] * sunIn[1] + sunIn[2] * sunIn[2]);
    for (int i = 0; i < 3; ++i) sunDir[i] = sunIn[i] / sl;
    tanR = r100 ? std::tan(static_cast<float>(r100) * 0.01f * 3.14159265358979f / 180.0f) : 0.0f;
    const int Ktot = tanR > 0.0f ? 32 : 16;
    const uint32_t side = (static_cast<uint32_t>(mapSide) - 2) / kChunkQuads + 1, count = side * side;
    const float span = 128.0f * static_cast<float>(std::max(mapSide - 1, 1));
    std::printf("dump: %zu instances, %zu types, %zu alpha planes, mapSide %d, side %u, sun (%.4f %.4f %.4f) r100=%u sway=%.3f treeTopZ=%.1f tet=%u, load %.2fs\n",
                insts.size(), types.size(), planes.size(), mapSide, side, sunIn[0], sunIn[1], sunIn[2], r100, swayT, treeTopZ, tetSlots, secs());
    char cfg[64]; std::snprintf(cfg, sizeof cfg, "threads=%d", threads);
    dev = rtcNewDevice(cfg);
    if (!dev) { std::fprintf(stderr, "embree device failed\n"); return 4; }
    std::vector<uint8_t> coarse(static_cast<size_t>(count) * kCells * kCells, 255);
    std::vector<uint32_t> table(static_cast<size_t>(count) * kBlocks, 0), pool;
    const float lz = std::max(sunDir[2], 0.05f), kx = -sunDir[0] / lz, ky = -sunDir[1] / lz;
    for (uint32_t c = 0; c < count; ++c) {
        if (only >= 0 && static_cast<int>(c) != only) continue;
        const double tc = secs(); const uint64_t rays0 = gRays.load();
        const float x0 = static_cast<float>(c % side) * kChunkWorld - halfMap, y0 = halfMap - static_cast<float>(c / side) * kChunkWorld;
        // which trees can reach the chunk (swept down to the lowest ground) and which cells they can shade (the game's list rule: height + 40, pad 30)
        std::vector<int> use; std::vector<uint8_t> tile(128 * 128, 0);   // 8x8-cell tiles
        for (size_t i = 0; i < insts.size(); ++i) {
            const Inst& in = insts[i];
            // The reach of the shadow: march each top corner of the tree's box along the sun ray down to the terrain (a slope below the tree
            // lengthens the shadow far past height * tan; the game's own list rule of height + 40 wu missed those streaks).
            float ax0 = in.bmin[0], ax1 = in.bmax[0], ay0 = in.bmin[1], ay1 = in.bmax[1];
            for (int cc = 0; cc < 4; ++cc) {
                float px = (cc & 1) ? in.bmax[0] : in.bmin[0], py = (cc & 2) ? in.bmax[1] : in.bmin[1], pz = in.bmax[2];
                for (int step = 0; step < 4000; ++step) {
                    px -= sunDir[0] * 4.0f; py -= sunDir[1] * 4.0f; pz -= sunDir[2] * 4.0f;
                    if (pz <= receiverHeight((px + halfMap) / 128.0f, (halfMap - py) / 128.0f) + 1.0f) break;
                }
                ax0 = std::min(ax0, px); ax1 = std::max(ax1, px); ay0 = std::min(ay0, py); ay1 = std::max(ay1, py);
            }
            ax0 -= 30.0f; ax1 += 30.0f; ay0 -= 30.0f; ay1 += 30.0f;
            if (ax1 < x0 || ax0 > x0 + kChunkWorld || ay1 < y0 - kChunkWorld || ay0 > y0) continue;
            use.push_back(static_cast<int>(i));
            const int tx0 = std::clamp(static_cast<int>(std::floor((ax0 - x0) / 20.0f)), 0, 127), tx1 = std::clamp(static_cast<int>(std::floor((ax1 - x0) / 20.0f)), 0, 127);
            const int ty0 = std::clamp(static_cast<int>(std::floor((y0 - ay1) / 20.0f)), 0, 127), ty1 = std::clamp(static_cast<int>(std::floor((y0 - ay0) / 20.0f)), 0, 127);
            for (int ty = ty0; ty <= ty1; ++ty) for (int tx = tx0; tx <= tx1; ++tx) tile[ty * 128 + tx] = 1;
        }
        std::vector<uint32_t> tl; for (uint32_t i = 0; i < tile.size(); ++i) if (tile[i]) tl.push_back(i);
        if (use.empty() || tl.empty()) { std::printf("chunk %u: no trees reach it (%zu instances), %.2fs\n", c, use.size(), secs() - tc); continue; }
        ChunkScene cs; buildScene(cs, use);
        if (const char* pr = std::getenv("TSB_PROBE")) {   // "chunk:px,py;px,py": the 32 rays of single coarse cells against this chunk's scene and against every tree
            int pc = 0; if (std::sscanf(pr, "%d:", &pc) == 1 && pc == static_cast<int>(c)) {
                std::vector<int> all; for (size_t i = 0; i < insts.size(); ++i) all.push_back(static_cast<int>(i));
                ChunkScene full; buildScene(full, all);
                for (const char* q = std::strchr(pr, ':'); q && *q; q = std::strchr(q + 1, ';')) {
                    int px, py; if (std::sscanf(q + 1, "%d,%d", &px, &py) != 2) continue;
                    const float gx = (static_cast<float>(c % side) + (px + 0.5f) / 1024.0f) * (kChunkWorld / 128.0f), gy = (static_cast<float>(c / side) + (py + 0.5f) / 1024.0f) * (kChunkWorld / 128.0f);
                    const V3 n = cellNormal(gx, gy);
                    int hitsChunk = 0, hitsFull = 0; float t0h = -1; int inst0 = -1;
                    for (int k = 0; k < Ktot; ++k) {
                        hitsChunk += treeRay(cs.scene, gx, gy, kTexel, k, Ktot, n, span) == 0.0f;
                        hitsFull += treeRay(full.scene, gx, gy, kTexel, k, Ktot, n, span) == 0.0f;
                    }
                    std::printf("probe cell (%d,%d) ground z %.1f: rays blocked of %d: chunk scene %d, all trees %d; (chunk %zu of %zu trees in scene)\n", px, py, receiverHeight(gx, gy), Ktot, hitsChunk, hitsFull, use.size(), insts.size());
                    (void)t0h; (void)inst0;
                    {   // which tree boxes does the middle ray of this cell cross?
                        const V3 d = discDir(0, Ktot); const V3 o = V3{gx * 128.0f - halfMap, -(gy * 128.0f - halfMap), receiverHeight(gx, gy)};
                        int shown = 0;
                        for (size_t i = 0; i < insts.size() && shown < 6; ++i) {
                            const Inst& in = insts[i]; float t0 = 0.5f, t1 = 3000.0f; bool ok = true;
                            const float oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
                            for (int a = 0; a < 3 && ok; ++a) {
                                if (std::fabs(dd[a]) < 1e-9f) { ok = oo[a] >= in.bmin[a] && oo[a] <= in.bmax[a]; continue; }
                                float ta = (in.bmin[a] - oo[a]) / dd[a], tb = (in.bmax[a] - oo[a]) / dd[a]; if (ta > tb) std::swap(ta, tb);
                                t0 = std::max(t0, ta); t1 = std::min(t1, tb); ok = t0 <= t1;
                            }
                            if (ok) { size_t tr = 0; for (auto& g : types[in.type].geos) tr += g.tri.size() / 15;
                                std::printf("   box crossed: instance %zu type %d (%zu tris, %zu geos) at t=%.0f..%.0f, box z %.0f..%.0f\n", i, in.type, tr, types[in.type].geos.size(), t0, t1, in.bmin[2], in.bmax[2]); ++shown; }
                        }
                    }
                }
                freeScene(full);
            }
        }
        const double tb = secs() - tc;
        const float cx = static_cast<float>(c % side), cy = static_cast<float>(c / side);
        uint8_t* cb = &coarse[static_cast<size_t>(c) * kCells * kCells];
        parallelFor(tl.size(), threads, [&](size_t ti) {   // coarse cells, one 8x8 tile per job
            const uint32_t bx = tl[ti] & 127, by = tl[ti] >> 7;
            for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x) {
                const uint32_t px = bx * 8 + x, py = by * 8 + y;
                const float gx = (cx + (static_cast<float>(px) + 0.5f) / 1024.0f) * (kChunkWorld / 128.0f), gy = (cy + (static_cast<float>(py) + 0.5f) / 1024.0f) * (kChunkWorld / 128.0f);
                cb[py * kCells + px] = cellByte(cs.scene, gx, gy, kTexel, Ktot, span);
            }
        });
        const double tcoarse = secs() - tc;
        // findMixed: a block is mixed when a coarse cell of it or of its 8 neighbour blocks is partly shaded
        std::vector<uint32_t> mixed;
        for (uint32_t b = 0; b < kBlocks; ++b) {
            const int bx = b & 127, by = b >> 7; bool m = false;
            for (int y = by * 8 - 8; y < by * 8 + 16 && !m; ++y) for (int x = bx * 8 - 8; x < bx * 8 + 16; ++x) {
                const uint8_t v = cb[std::clamp(y, 0, 1023) * kCells + std::clamp(x, 0, 1023)];
                if (v != 0 && v != 255) { m = true; break; }
            }
            if (m) mixed.push_back(b);
        }
        const uint32_t slot0 = static_cast<uint32_t>(pool.size() / 64);
        pool.resize(pool.size() + mixed.size() * 64, 0);
        for (size_t i = 0; i < mixed.size(); ++i) table[static_cast<size_t>(c) * kBlocks + mixed[i]] = slot0 + static_cast<uint32_t>(i) + 1;
        parallelFor(mixed.size(), threads, [&](size_t i) {   // fine cells: one block per job, 16x16 cells of 1.25 wu in 64 words of four
            const uint32_t bx = mixed[i] & 127, by = mixed[i] >> 7; uint32_t* out = &pool[(static_cast<size_t>(slot0) + i) * 64];
            for (uint32_t li = 0; li < 64; ++li) {
                const uint32_t fy = by * 16 + (li >> 2), fx0 = bx * 16 + (li & 3) * 4; uint32_t word = 0;
                for (uint32_t k = 0; k < 4; ++k) {
                    const float gx = (cx + (static_cast<float>(fx0 + k) + 0.5f) / 2048.0f) * (kChunkWorld / 128.0f), gy = (cy + (static_cast<float>(fy) + 0.5f) / 2048.0f) * (kChunkWorld / 128.0f);
                    word |= static_cast<uint32_t>(cellByte(cs.scene, gx, gy, 0.5f * kTexel, Ktot, span)) << (8 * k);
                }
                out[li] = word;
            }
        });
        const uint64_t rays = gRays.load() - rays0; const double dt = secs() - tc;
        std::printf("chunk %u: %zu instances, %llu triangles, %zu coarse tiles, %zu blocks with slots, %llu rays; build %.2fs coarse %.2fs total %.2fs (%.1f M rays/s)\n",
                    c, use.size(), static_cast<unsigned long long>(cs.tris), tl.size(), mixed.size(), static_cast<unsigned long long>(rays), tb, tcoarse - tb, dt, rays / 1e6 / std::max(dt - tb, 1e-3));
        std::fflush(stdout);
        freeScene(cs);
    }
    // file: TSH2 header, zlib of [coarse][nSlots][table][pool]
    const uint32_t nSlots = static_cast<uint32_t>(pool.size() / 64);
    std::vector<uint8_t> raw(coarse.size() + 4 + table.size() * 4 + pool.size() * 4);
    std::memcpy(raw.data(), coarse.data(), coarse.size());
    std::memcpy(raw.data() + coarse.size(), &nSlots, 4);
    std::memcpy(raw.data() + coarse.size() + 4, table.data(), table.size() * 4);
    std::memcpy(raw.data() + coarse.size() + 4 + table.size() * 4, pool.data(), pool.size() * 4);
    uLongf plen = compressBound(static_cast<uLong>(raw.size())); std::vector<uint8_t> packed(plen);
    if (compress2(packed.data(), &plen, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) return 5;
    const uint32_t hdr[5] = {0x32485354u, count, static_cast<uint32_t>(key & 0xFFFFFFFFu), static_cast<uint32_t>(key >> 32), static_cast<uint32_t>(raw.size())};
    FILE* o = std::fopen(argv[2], "wb"); if (!o) return 6;
    std::fwrite(hdr, 4, 5, o); std::fwrite(packed.data(), 1, plen, o); std::fclose(o);
    std::printf("wrote %s: %u slots, %lu bytes packed, total %.2fs, %llu rays\n", argv[2], nSlots, static_cast<unsigned long>(plen + 20), secs(), static_cast<unsigned long long>(gRays.load()));
    rtcReleaseDevice(dev);
    return 0;
}
