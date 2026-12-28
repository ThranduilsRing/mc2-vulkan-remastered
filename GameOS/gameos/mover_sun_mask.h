// mover_sun_mask.h -- boxes of what the movers TLAS holds, and a wrapped bit grid across the sun of the cells a ray to the sun can meet one from. A clear
// cell needs no mover ray. Cells wrap (coordinate mod kMaskN), so two places can share one: that costs a ray, never a shadow. The shader reads it in
// rt_sun_shadow (rtSunMoverMayHit) with the same cell and n.
#ifndef MC2_MOVER_SUN_MASK_H
#define MC2_MOVER_SUN_MASK_H
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace mc2vk::rt::scene {

struct CasterBox { float c[3]; float ax[3][3]; };   // MC2 world: centre and three half axes

// One run's vertices per bone, in bind space.
struct BoneBox { uint32_t bone; float lo[3], hi[3]; };
struct RunBones { bool ok = true; std::vector<BoneBox> bones; };

class RunBoneCache {
public:
    const RunBones& get(const void* vbo, uint64_t vertices, uint32_t gen, int32_t baseVertex, uint32_t count) {
        if (gen != gen_ || vbo != vbo_) { map_.clear(); gen_ = gen; vbo_ = vbo; }
        auto [it, fresh] = map_.try_emplace({baseVertex, count});
        if (!fresh) return it->second;
        RunBones& r = it->second;
        if (!vbo || baseVertex < 0 || static_cast<uint64_t>(baseVertex) + count > vertices) { r.ok = false; return r; }
        const auto* v = static_cast<const uint8_t*>(vbo) + static_cast<size_t>(baseVertex) * 40;
        for (uint32_t i = 0; i < count; ++i, v += 40) {
            float p[3];
            std::memcpy(p, v, 12);
            const uint8_t *bi = v + 24, *bw = v + 28;
            if (bw[0] + bw[1] + bw[2] + bw[3] != 255 || (bw[0] != 0) + (bw[1] != 0) + (bw[2] != 0) + (bw[3] != 0) != 1) r.ok = false;   // a blend can leave every bone's box: no bound
            for (int k = 0; k < 4; ++k) {
                if (bw[k] == 0) continue;
                auto b = std::find_if(r.bones.begin(), r.bones.end(), [&](const BoneBox& x) { return x.bone == bi[k]; });
                if (b == r.bones.end()) { r.bones.push_back({bi[k], {1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}}); b = r.bones.end() - 1; }
                for (int a = 0; a < 3; ++a) { b->lo[a] = std::min(b->lo[a], p[a]); b->hi[a] = std::max(b->hi[a], p[a]); }
            }
        }
        return r;
    }
private:
    const void* vbo_ = nullptr;
    uint32_t gen_ = ~0u;
    std::map<std::pair<int32_t, uint32_t>, RunBones> map_;
};

// Appends one box per bone the run uses; false = no bound (the caller must trace). mech_skin.comp: out = sum w * (row vector v * bone), Stuff space.
inline bool runBoxes(const RunBones& r, const float* bones, uint32_t boneCount, uint32_t base, std::vector<CasterBox>& out) {
    if (!r.ok) return false;
    for (const BoneBox& b : r.bones) {
        if (base + b.bone >= boneCount) return false;
        const float* m = bones + static_cast<size_t>(base + b.bone) * 16;
        CasterBox x;
        float c[3];
        for (int j = 0; j < 3; ++j) {
            c[j] = m[12 + j];
            for (int a = 0; a < 3; ++a) c[j] += 0.5f * (b.lo[a] + b.hi[a]) * m[a * 4 + j];
        }
        x.c[0] = -c[0]; x.c[1] = c[2]; x.c[2] = c[1];
        for (int a = 0; a < 3; ++a) {
            const float h = 0.5f * (b.hi[a] - b.lo[a]);
            x.ax[a][0] = -h * m[a * 4 + 0]; x.ax[a][1] = h * m[a * 4 + 2]; x.ax[a][2] = h * m[a * 4 + 1];
        }
        for (float f : x.c) if (!std::isfinite(f)) return false;
        out.push_back(x);
    }
    return true;
}

inline CasterBox localBox(const float (&xf)[12], const float* lohi) {   // lo xyz, hi xyz; xf row-major 3x4
    CasterBox x;
    for (int j = 0; j < 3; ++j) {
        x.c[j] = xf[j * 4 + 3];
        for (int a = 0; a < 3; ++a) {
            x.c[j] += xf[j * 4 + a] * 0.5f * (lohi[a] + lohi[a + 3]);
            x.ax[a][j] = xf[j * 4 + a] * 0.5f * (lohi[a + 3] - lohi[a]);
        }
    }
    return x;
}

// The mask's shape: kMaskCell wu cells across the sun, kMaskN per side, one bit each.
constexpr float kMaskCell = 16.0f;
constexpr uint32_t kMaskN = 256;
constexpr uint32_t kMaskWords = kMaskN * kMaskN / 32;

// The basis of rtSunRing (rt_sun_shadow): T = normalize(cross(L, |L.z| < 0.99 ? z : x)), B = cross(L, T).
inline void sunBasis(const float* sun, float (&L)[3], float (&T)[3], float (&B)[3]) {
    const float n = std::sqrt(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
    for (int i = 0; i < 3; ++i) L[i] = sun[i] / n;
    const bool z = std::abs(L[2]) < 0.99f;
    const float u[3] = {z ? 0.0f : 1.0f, 0.0f, z ? 1.0f : 0.0f};
    const float t[3] = {L[1] * u[2] - L[2] * u[1], L[2] * u[0] - L[0] * u[2], L[0] * u[1] - L[1] * u[0]};
    const float k = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
    for (int i = 0; i < 3; ++i) T[i] = t[i] / k;
    B[0] = L[1] * T[2] - L[2] * T[1]; B[1] = L[2] * T[0] - L[0] * T[2]; B[2] = L[0] * T[1] - L[1] * T[0];
}

// The cells (unwrapped, inclusive, across T then B) a ray from a receiver at z >= minZ can meet this box from. A ray of the sun disk (half-angle tan = tanT) strays
// at most t * tanT from the sun line over its length t, and it only reaches the box top within (top - minZ) / (L.z - tanT) of the sun line: that reach, the
// ray's own cap (2048) otherwise, grows the box; so does one cell, which covers the normal offset of the ray start (the shader asks at the offset origin) and float
// rounding of the cell edge. A range wider than the grid is cut at kMaskN cells: it covers every cell anyway.
inline void boxCells(const CasterBox& b, const float (&L)[3], const float (&T)[3], const float (&B)[3], float tanT, float minZ, int64_t (&i0)[2], int64_t (&i1)[2]) {
    const float* ax[2] = {T, B};
    float top = b.c[2];
    for (int a = 0; a < 3; ++a) top += std::abs(b.ax[a][2]);
    const float rise = L[2] - tanT;
    const float reach = rise > 0.001f ? std::clamp((top - minZ) / rise, 0.0f, 2048.0f) : 2048.0f;
    for (int d = 0; d < 2; ++d) {
        float c = 0, h = reach * tanT + kMaskCell;
        for (int j = 0; j < 3; ++j) c += b.c[j] * ax[d][j];
        for (int a = 0; a < 3; ++a) { float e = 0; for (int j = 0; j < 3; ++j) e += b.ax[a][j] * ax[d][j]; h += std::abs(e); }
        if (!std::isfinite(c) || !std::isfinite(h)) { c = 0.0f; h = 1e9f; }   // no bound: every cell
        i0[d] = static_cast<int64_t>(std::floor(std::clamp(c - h, -1e9f, 1e9f) / kMaskCell));
        i1[d] = static_cast<int64_t>(std::floor(std::clamp(c + h, -1e9f, 1e9f) / kMaskCell));
        i1[d] = std::min(i1[d], i0[d] + static_cast<int64_t>(kMaskN) - 1);
    }
}

// words: kMaskWords. A box with a NaN or infinite part sets every bit.
inline void rasterMask(std::span<const CasterBox> boxes, const float* sun, float tanT, float minZ, std::span<uint32_t> words) {
    std::fill(words.begin(), words.end(), 0u);
    float L[3], T[3], B[3];
    sunBasis(sun, L, T, B);
    for (const CasterBox& b : boxes) {
        int64_t i0[2], i1[2];
        boxCells(b, L, T, B, tanT, minZ, i0, i1);
        for (int64_t y = i0[1]; y <= i1[1]; ++y)
            for (int64_t x = i0[0]; x <= i1[0]; ++x) {
                const uint32_t bit = static_cast<uint32_t>(x & (kMaskN - 1)) + static_cast<uint32_t>(y & (kMaskN - 1)) * kMaskN;
                words[bit >> 5] |= 1u << (bit & 31u);
            }
    }
}

}  // namespace mc2vk::rt::scene
#endif
