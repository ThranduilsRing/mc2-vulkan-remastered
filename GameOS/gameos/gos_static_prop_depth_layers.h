// Static-prop depth layers. Header-only, so it is unit-tested.
// A prop mesh can carry several same-facing triangles on one surface (glass roof plus a mullion layer, or the same
// triangle authored twice). Their depths differ by less than the depth buffer resolves, so the winning triangle
// flips with sub-pixel camera motion and the surface shimmers. At prop build time we drop exact duplicates (the last
// authored copy stays) and lift each later overlapping layer along its front normal, so draw order is decided by
// geometry instead of rounding.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace mc2_prop {

struct DepthLayerPlan {
    std::vector<uint8_t> drop;   // per triangle: 1 = exact duplicate of a later triangle, do not emit
    std::vector<float>   lift;   // per triangle: world offset along nx/ny/nz (0 for the base layer)
    std::vector<float>   nx, ny, nz;  // per triangle: unit front normal (valid where lift != 0)
    uint32_t dropped = 0, lifted = 0;
};

namespace detail {
struct V3 { float x, y, z; };
inline V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

struct TriInfo {
    V3 p[3];
    V3 n;          // unit winding normal (zero when degenerate)
    V3 lo, hi;     // bounds
    bool ok = false;
};

// Positive-area overlap of two coplanar triangles (touching edges do not count). Separating-axis test in 3D using
// the in-plane edge normals of both triangles.
inline bool coplanarOverlap(const TriInfo& a, const TriInfo& b, float slack)
{
    for (int pass = 0; pass < 2; ++pass) {
        const TriInfo& s = pass ? b : a;
        const TriInfo& o = pass ? a : b;
        for (int e = 0; e < 3; ++e) {
            const V3 edge = sub(s.p[(e + 1) % 3], s.p[e]);
            V3 axis = cross(s.n, edge);
            const float len = std::sqrt(dot(axis, axis));
            if (len < 1e-12f) continue;
            axis = {axis.x / len, axis.y / len, axis.z / len};
            float aMin = 1e30f, aMax = -1e30f, bMin = 1e30f, bMax = -1e30f;
            for (int i = 0; i < 3; ++i) {
                const float da = dot(axis, a.p[i]), db = dot(axis, b.p[i]);
                aMin = std::min(aMin, da); aMax = std::max(aMax, da);
                bMin = std::min(bMin, db); bMax = std::max(bMax, db);
            }
            (void)o;
            if (aMax <= bMin + slack || bMax <= aMin + slack) return false;
        }
    }
    return true;
}

inline int64_t quant(float v) { return static_cast<int64_t>(std::llround(static_cast<double>(v) * 4096.0)); }
} // namespace detail

// Vertex needs .position.{x,y,z} and .normal.{x,y,z}; Tri needs Vertices[3]. `eps` is the lift per layer (mesh
// units); `planeTol` the largest plane-to-plane distance still treated as one surface.
template <class Vertex, class Tri>
inline DepthLayerPlan planDepthLayers(std::span<const Vertex> verts, std::span<const Tri> tris, float eps, float planeTol)
{
    using namespace detail;
    const size_t n = tris.size();
    DepthLayerPlan plan;
    plan.drop.assign(n, 0);
    plan.lift.assign(n, 0.0f);
    plan.nx.assign(n, 0.0f); plan.ny.assign(n, 0.0f); plan.nz.assign(n, 0.0f);
    if (n < 2) return plan;

    std::vector<TriInfo> info(n);
    double facing = 0.0;  // > 0: winding normal agrees with the authored vertex normals
    for (size_t t = 0; t < n; ++t) {
        TriInfo& ti = info[t];
        bool inRange = true;
        V3 vn{0, 0, 0};
        for (int k = 0; k < 3; ++k) {
            const uint32_t vi = tris[t].Vertices[k];
            if (vi >= verts.size()) { inRange = false; break; }
            const auto& v = verts[vi];
            ti.p[k] = {v.position.x, v.position.y, v.position.z};
            vn = {vn.x + v.normal.x, vn.y + v.normal.y, vn.z + v.normal.z};
        }
        if (!inRange) continue;
        V3 c = cross(sub(ti.p[1], ti.p[0]), sub(ti.p[2], ti.p[0]));
        const float len = std::sqrt(dot(c, c));
        if (len < 1e-9f) continue;
        ti.n = {c.x / len, c.y / len, c.z / len};
        ti.lo = ti.hi = ti.p[0];
        for (int k = 1; k < 3; ++k) {
            const V3& q = ti.p[k];
            ti.lo = {q.x < ti.lo.x ? q.x : ti.lo.x, q.y < ti.lo.y ? q.y : ti.lo.y, q.z < ti.lo.z ? q.z : ti.lo.z};
            ti.hi = {q.x > ti.hi.x ? q.x : ti.hi.x, q.y > ti.hi.y ? q.y : ti.hi.y, q.z > ti.hi.z ? q.z : ti.hi.z};
        }
        ti.ok = true;
        facing += dot(ti.n, vn) > 0 ? 1.0 : (dot(ti.n, vn) < 0 ? -1.0 : 0.0);
    }
    // Front normal = winding normal in the mesh's own convention, taken from the authored vertex normals.
    const float frontSign = facing >= 0.0 ? 1.0f : -1.0f;
    for (auto& ti : info) if (ti.ok) ti.n = {ti.n.x * frontSign, ti.n.y * frontSign, ti.n.z * frontSign};

    // 1) Exact duplicates: same corner positions in the same cyclic order. The last authored copy is kept.
    {
        struct Key {   // corner positions, then texture index and corner UVs (a copy with other art is not a duplicate)
            int64_t q[16];
            bool operator==(const Key& o) const { return std::equal(q, q + 16, o.q); }
        };
        struct KeyHash {
            size_t operator()(const Key& k) const {
                uint64_t h = 1469598103934665603ull;
                for (int64_t v : k.q) { h ^= static_cast<uint64_t>(v); h *= 1099511628211ull; }
                return static_cast<size_t>(h);
            }
        };
        std::unordered_map<Key, size_t, KeyHash> last;
        last.reserve(n);
        for (size_t t = 0; t < n; ++t) {
            if (!info[t].ok) continue;
            int start = 0;
            auto lessV = [&](int a, int b) {
                const auto& pa = info[t].p[a]; const auto& pb = info[t].p[b];
                const int64_t ka[3] = {quant(pa.x), quant(pa.y), quant(pa.z)};
                const int64_t kb[3] = {quant(pb.x), quant(pb.y), quant(pb.z)};
                return std::lexicographical_compare(ka, ka + 3, kb, kb + 3);
            };
            for (int k = 1; k < 3; ++k) if (lessV(k, start)) start = k;
            Key key{};
            for (int k = 0; k < 3; ++k) {
                const auto& p = info[t].p[(start + k) % 3];
                key.q[k * 3 + 0] = quant(p.x); key.q[k * 3 + 1] = quant(p.y); key.q[k * 3 + 2] = quant(p.z);
            }
            if constexpr (requires { tris[t].localTextureHandle; tris[t].uvdata.u0; }) {
                const auto& uv = tris[t].uvdata;
                const float u[3] = {uv.u0, uv.u1, uv.u2}, v[3] = {uv.v0, uv.v1, uv.v2};
                key.q[9] = static_cast<int64_t>(tris[t].localTextureHandle);
                for (int k = 0; k < 3; ++k) { key.q[10 + k * 2] = quant(u[(start + k) % 3]); key.q[11 + k * 2] = quant(v[(start + k) % 3]); }
            }
            auto [it, inserted] = last.try_emplace(key, t);
            if (!inserted) {
                auto& [ignoredKey, kept] = *it;
                plan.drop[kept] = 1;
                kept = t;
                ++plan.dropped;
            }
        }
    }

    // 2) Near-coplanar same-facing overlap: each later layer sits one eps above the highest earlier layer it covers.
    std::vector<uint32_t> order;
    order.reserve(n);
    for (size_t t = 0; t < n; ++t) if (info[t].ok && !plan.drop[t]) order.push_back(static_cast<uint32_t>(t));
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return info[a].lo.x < info[b].lo.x; });
    std::vector<std::vector<uint32_t>> earlier(n);  // earlier[j] = lower-index triangles overlapping j on one surface
    const float slack = std::max(1e-5f, eps * 1e-3f);
    for (size_t oi = 0; oi < order.size(); ++oi) {
        const uint32_t a = order[oi];
        for (size_t oj = oi + 1; oj < order.size(); ++oj) {
            const uint32_t b = order[oj];
            if (info[b].lo.x > info[a].hi.x + planeTol) break;
            if (info[b].lo.y > info[a].hi.y + planeTol || info[a].lo.y > info[b].hi.y + planeTol) continue;
            if (info[b].lo.z > info[a].hi.z + planeTol || info[a].lo.z > info[b].hi.z + planeTol) continue;
            if (dot(info[a].n, info[b].n) < 0.9999f) continue;
            bool onPlane = true;
            for (int k = 0; k < 3 && onPlane; ++k) {
                onPlane = std::fabs(dot(info[a].n, sub(info[b].p[k], info[a].p[0]))) <= planeTol
                    && std::fabs(dot(info[b].n, sub(info[a].p[k], info[b].p[0]))) <= planeTol;
            }
            if (!onPlane || !coplanarOverlap(info[a], info[b], slack)) continue;
            if (a > b) earlier[a].push_back(b);
            else earlier[b].push_back(a);
        }
    }
    std::vector<uint32_t> layer(n, 0);
    for (size_t t = 0; t < n; ++t) {
        for (uint32_t e : earlier[t]) layer[t] = std::max(layer[t], layer[e] + 1);
        if (layer[t] == 0) continue;
        plan.lift[t] = eps * static_cast<float>(layer[t]);
        plan.nx[t] = info[t].n.x; plan.ny[t] = info[t].n.y; plan.nz[t] = info[t].n.z;
        ++plan.lifted;
    }
    return plan;
}

// Two placements of one prop type that overlap (Metropolitan's back-to-back hangars share 43 units of a flat roof) put
// coplanar copies of the same surfaces in one place, and the winner flips with the camera. The newest placement is
// scaled about its own origin by (1 + step) per placement it overlaps, so its shared surfaces sit just outside the
// earlier ones'. The new instance takes the lowest layer (0 = as placed, 1 = 1 + step, 2 = 1 + 2 * step) that no placement
// its world box overlaps holds, so a chain of placements alternates instead of growing. `store[last]` is the new instance;
// `lo`/`hi` are the type's local bounds. Returns true when the instance was scaled.
template <class Inst>
inline bool separateOverlappingPlacement(std::span<Inst> store, const float (&lo)[3], const float (&hi)[3], float step)
{
    if (store.size() < 2) return false;
    Inst& n = store.back();
    const auto worldBox = [&](const float* m, float* wlo, float* whi) {   // row-major, translation in column 3
        for (int r = 0; r < 3; ++r) {
            wlo[r] = whi[r] = m[r * 4 + 3];
            for (int c = 0; c < 3; ++c) {
                const float a = m[r * 4 + c] * lo[c], b = m[r * 4 + c] * hi[c];
                wlo[r] += std::min(a, b); whi[r] += std::max(a, b);
            }
        }
    };
    const float* m = n.modelMatrix;
    float nlo[3], nhi[3];
    worldBox(m, nlo, nhi);
    const float base = std::sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]);
    bool used[3] = {};
    for (size_t i = 0; i + 1 < store.size(); ++i) {
        const float* o = store[i].modelMatrix;
        float olo[3], ohi[3];
        worldBox(o, olo, ohi);
        // Positive overlap on every axis the type has extent on; the margin keeps layer growth from turning a touch into overlap.
        bool overlap = true;
        for (int r = 0; r < 3 && overlap; ++r) {
            const float extent = nhi[r] - nlo[r], margin = 2.0f * step * extent + 1e-4f;
            const float lower = std::max(nlo[r], olo[r]);
            const float upper = std::min(nhi[r], ohi[r]);
            overlap = upper - lower > (extent > 1e-4f ? margin : -margin);
        }
        if (!overlap) continue;
        const float s = std::sqrt(o[0] * o[0] + o[4] * o[4] + o[8] * o[8]);
        const long l = base > 0.0f ? std::lround(std::max(0.0f, s / base - 1.0f) / step) : 0;
        used[std::min(l, 2L)] = true;
    }
    const int layer = !used[0] ? 0 : !used[1] ? 1 : 2;
    if (layer == 0) return false;
    const float k = 1.0f + step * static_cast<float>(layer);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) n.modelMatrix[r * 4 + c] *= k;
    return true;
}

} // namespace mc2_prop
