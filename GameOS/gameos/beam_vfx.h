#pragma once
// Resolution-independent laser beams: the pure pieces shared by the bolt draw (code/weaponbolt_render.cpp) and the VFX tube
// bridge (gos_particle_bridge_tube.cpp). The beam is drawn by the VFX island at swapchain resolution, depth-tested against
// the scene, with its cross-section and pulse shape evaluated analytically in vfx_particle.frag (flag kBeamFlag) instead of
// stretching a 32..64 px texture through the HUD tail. doctest: tests/unit/test_beam_vfx.cpp.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace mc2::beam_vfx {

// Profile ids mirror the table in vfx_particle.frag (beamProfile). 0 = not one of the stock sprites: the caller keeps
// the classic textured beam for mod-supplied sprites.
inline unsigned profileForTexture(const char* name) {
    if (!name) return 0;
    const char* base = name;
    for (const char* p = name; *p; ++p)
        if (*p == '/' || *p == '\\') base = p + 1;
    char lower[16]{};
    unsigned n = 0;
    for (; base[n] && base[n] != '.' && n < 15; ++n) lower[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(base[n])));
    if (base[n] && base[n] != '.') return 0;
    const char* const names[4] = {"fx_laser01", "fx_laser02", "fx_laser03", "fx_laser04"};
    for (unsigned i = 0; i < 4; ++i)
        if (std::string_view(lower, n) == names[i]) return i + 1;
    return 0;
}

// Vertex flag layout (RenderVertex::flags): bit 12 beam, 13..15 profile, 16..23 scroll phase (1/256 period), 24..31 period in world units.
inline constexpr uint32_t kBeamFlag = 4096u;
inline constexpr int kBeamBlendBit = 512;   // gos_tube_ribbon_enqueue blendMode: bit 9 = beam, payload from bit 10, low byte = blend recipe 5 (ONE, 1-SRC_ALPHA)

inline uint32_t packPayload(unsigned profile, float startUV, float unitLength, float uvRepeat) {
    const float phase = startUV - std::floor(startUV);
    const unsigned ph = std::min(255u, static_cast<unsigned>(phase * 256.0f));
    float period = (uvRepeat > 0.0f && unitLength > 0.0f) ? unitLength / uvRepeat : 255.0f;
    const unsigned per = static_cast<unsigned>(std::clamp(std::lround(period), 1l, 255l));
    return (profile & 7u) | (ph << 3) | (per << 11);
}
inline int blendWord(uint32_t payload) { return 5 | kBeamBlendBit | static_cast<int>(payload << 10); }
inline uint32_t vertexFlags(int blendWord) {
    const uint32_t payload = static_cast<uint32_t>(blendWord) >> 10;
    return kBeamFlag | ((payload & 7u) << 13) | (((payload >> 3) & 255u) << 16) | (((payload >> 11) & 255u) << 24);
}

// Two crossed ribbons x four cross-sections (start, start cap, end cap, end), two edge vertices each.
// Candidate look (MC2_BEAM_DEV bit 2): the ribbon is this many times wider than the beam so the shader can draw a wide glow around it.
// Must equal kLookWidth in vfx_particle.frag.
inline constexpr float kLookWidth = 3.0f;
inline constexpr float kMinBeamPx = 8.0f;   // thinnest ribbon cross-section on screen: the bright core stays above ~1 px
inline constexpr unsigned kSections = 4, kVerts = 16, kIndices = 36;

struct Geometry {
    float position[kVerts][3];
    float color[kVerts][4];
    float uv[kVerts][2];
    unsigned short index[kIndices];
};

// edge[ribbon][section 0 = start, 1 = end][side]; positions in MC2 world. Colours are 0..1 tints (start, end).
inline void build(Geometry& g, const float edge[2][2][2][3], const float startRgb[3], const float endRgb[3]) {
    float len = 0, width = 0;
    for (int a = 0; a < 3; ++a) {
        const float c0 = 0.25f * (edge[0][0][0][a] + edge[0][0][1][a] + edge[1][0][0][a] + edge[1][0][1][a]);
        const float c1 = 0.25f * (edge[0][1][0][a] + edge[0][1][1][a] + edge[1][1][0][a] + edge[1][1][1][a]);
        len += (c1 - c0) * (c1 - c0);
        const float w = edge[0][0][1][a] - edge[0][0][0][a];
        width += w * w;
    }
    len = std::sqrt(len);
    width = std::sqrt(width);
    // Soft end cap: about one beam width, never more than half the beam. The muzzle end is nearly hard (the flash covers it, and the
    // sprite beam it replaces starts at full strength there).
    const float cap = std::min(std::max(width, 1e-3f), 0.5f * len);
    const float at[kSections] = {0.0f, 0.1f * cap, len - cap, len};
    const float fade[kSections] = {1.0f, 1.0f, 1.0f, 0.0f};
    for (unsigned r = 0; r < 2; ++r)
        for (unsigned s = 0; s < kSections; ++s) {
            const float t = len > 1e-4f ? at[s] / len : 0.0f;
            for (unsigned side = 0; side < 2; ++side) {
                const unsigned i = r * 8 + s * 2 + side;
                for (int a = 0; a < 3; ++a) {
                    const float p0 = edge[r][0][side][a], p1 = edge[r][1][side][a];
                    g.position[i][a] = p0 + (p1 - p0) * t;
                    g.color[i][a] = startRgb[a] + (endRgb[a] - startRgb[a]) * t;
                }
                g.color[i][3] = fade[s];
                g.uv[i][0] = at[s];
                g.uv[i][1] = side ? 0.999999f : 0.0f;
            }
        }
    unsigned n = 0;
    for (unsigned r = 0; r < 2; ++r)
        for (unsigned s = 0; s + 1 < kSections; ++s) {
            const unsigned short a = static_cast<unsigned short>(r * 8 + s * 2), b = a + 1, c = a + 2, d = a + 3;
            const unsigned short quad[6] = {a, c, d, a, b, d};
            for (unsigned short q : quad) g.index[n++] = q;
        }
}

// Keeps each cross-section at least `minPx` wide on screen: a thinner one is widened to minPx and its energy
// scaled by the ratio, so a distant or edge-on beam fades instead of aliasing. `mvp` is the column-major
// GL world-to-clip the island uses; positions are MC2 world. Returns the energy factor (1 = untouched).
inline float clampSection(float* e0, float* e1, const float* mvp, float widthPx, float heightPx, float minPx) {
    auto clip = [&](const float* p, float out[4]) {
        for (int r = 0; r < 4; ++r) out[r] = mvp[r] * p[0] + mvp[4 + r] * p[1] + mvp[8 + r] * p[2] + mvp[12 + r];   // the terrain MVP takes MC2 world
    };
    float c0[4], c1[4];
    clip(e0, c0);
    clip(e1, c1);
    if (!(c0[3] > 1e-3f) || !(c1[3] > 1e-3f)) return 1.0f;   // behind the near plane: the hardware clips it
    const float dx = (c0[0] / c0[3] - c1[0] / c1[3]) * 0.5f * widthPx;
    const float dy = (c0[1] / c0[3] - c1[1] / c1[3]) * 0.5f * heightPx;
    const float px = std::sqrt(dx * dx + dy * dy);
    if (px >= minPx) return 1.0f;
    if (px < 0.05f) return 0.0f;   // edge-on: the crossed ribbon carries the beam
    const float k = minPx / px;
    for (int a = 0; a < 3; ++a) {
        const float mid = 0.5f * (e0[a] + e1[a]);
        const float h = 0.5f * (e1[a] - e0[a]) * k;
        e0[a] = mid - h;
        e1[a] = mid + h;
    }
    return px / minPx;
}

// Candidate look energy particles (MC2_BEAM_DEV look bit): small soft HDR flecks strung along the beam segment, drawn as profile 7 through
// the same ribbon path. Stateless: positions come from a hash of (fleck index, seed) and slide along the beam with the sim's scroll phase
// `ph` (0..1, integer multiples only so the 1 -> 0 wrap is seamless); brightness re-rolls in steps of the phase. Each fleck is two crossed
// quads (the beam's two ribbon planes) so it never goes edge-on. uv.x runs along the fleck, uv.y across; colour = profile tint, a = energy.
inline constexpr unsigned kMaxFlecks = 64, kFleckVerts = kMaxFlecks * 8, kFleckIndices = kMaxFlecks * 12;
struct FleckMesh {
    float position[kFleckVerts][3];
    float color[kFleckVerts][4];
    float uv[kFleckVerts][2];
    unsigned short index[kFleckIndices];
    unsigned numVerts = 0, numIndices = 0;
};
inline float fleckHash(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return static_cast<float>(x & 0xffffffu) * (1.0f / 16777216.0f);
}
inline void buildFlecks(FleckMesh& m, const float edge[2][2][2][3], const float startRgb[3], const float endRgb[3], float ph, uint32_t seed) {
    m.numVerts = m.numIndices = 0;
    float c0[3], c1[3], s0[3], s1[3], len = 0, w0 = 0, w1 = 0;
    for (int a = 0; a < 3; ++a) {
        c0[a] = 0.25f * (edge[0][0][0][a] + edge[0][0][1][a] + edge[1][0][0][a] + edge[1][0][1][a]);
        c1[a] = 0.25f * (edge[0][1][0][a] + edge[0][1][1][a] + edge[1][1][0][a] + edge[1][1][1][a]);
        s0[a] = edge[0][0][1][a] - edge[0][0][0][a];
        s1[a] = edge[1][0][1][a] - edge[1][0][0][a];
        len += (c1[a] - c0[a]) * (c1[a] - c0[a]);
        w0 += s0[a] * s0[a];
        w1 += s1[a] * s1[a];
    }
    len = std::sqrt(len); w0 = std::sqrt(w0); w1 = std::sqrt(w1);
    if (!(len > 1.0f) || !(w0 > 1e-4f) || !(w1 > 1e-4f) || !std::isfinite(len)) return;
    float dir[3];
    for (int a = 0; a < 3; ++a) { dir[a] = (c1[a] - c0[a]) / len; s0[a] /= w0; s1[a] /= w1; }
    const float width = 0.5f * (w0 + w1);
    const unsigned count = std::min<unsigned>(kMaxFlecks, std::max<unsigned>(8u, static_cast<unsigned>(len / (1.2f * width))));
    const uint32_t step = static_cast<uint32_t>(ph * 48.0f);
    unsigned n = 0, k = 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t h = seed * 2654435761u + i * 40503u;
        const float speed = 1.0f + static_cast<float>(i % 3u);
        float t = fleckHash(h + 1u) + speed * ph;
        t -= std::floor(t);
        const float flick = fleckHash(h * 31u + step * 7919u);
        const float energy = (0.35f + 0.65f * flick) * (0.5f + fleckHash(h + 3u));
        const bool off = fleckHash(h + 4u) < 0.45f;
        const float lat = (fleckHash(h + 5u) - 0.5f) * (off ? 3.2f : 0.5f) * width;
        const float ang = 6.2831853f * fleckHash(h + 6u), ca = std::cos(ang), sa = std::sin(ang);
        const float size = width * (0.15f + 0.3f * fleckHash(h + 7u));   // half-size across
        const float half = size * (1.2f + 1.6f * fleckHash(h + 8u));      // half-length along (slight streak)
        float ctr[3], rgb[3];
        for (int a = 0; a < 3; ++a) {
            ctr[a] = c0[a] + dir[a] * (t * len) + (s0[a] * ca + s1[a] * sa) * lat;
            rgb[a] = startRgb[a] + (endRgb[a] - startRgb[a]) * t;
        }
        for (unsigned q = 0; q < 2; ++q) {
            const float* side = q ? s1 : s0;
            for (unsigned sec = 0; sec < 2; ++sec)
                for (unsigned e = 0; e < 2; ++e, ++n) {
                    for (int a = 0; a < 3; ++a) {
                        m.position[n][a] = ctr[a] + dir[a] * (sec ? half : -half) + side[a] * size * (e ? 1.0f : -1.0f);
                        m.color[n][a] = rgb[a];
                    }
                    m.color[n][3] = energy;
                    m.uv[n][0] = static_cast<float>(sec);
                    m.uv[n][1] = e ? 0.999999f : 0.0f;
                }
            const unsigned short a = static_cast<unsigned short>(n - 4);
            const unsigned short quad[6] = {a, static_cast<unsigned short>(a + 2), static_cast<unsigned short>(a + 3), a, static_cast<unsigned short>(a + 1), static_cast<unsigned short>(a + 3)};
            for (unsigned short qi : quad) m.index[k++] = qi;
        }
    }
    m.numVerts = n;
    m.numIndices = k;
}

}  // namespace mc2::beam_vfx
