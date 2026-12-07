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
inline constexpr float kMinBeamPx = 8.0f;   // thinnest ribbon cross-section on screen: the bright core stays above ~1 px
inline constexpr unsigned kSections = 4, kVerts = 16, kIndices = 36;

// Candidate look tube (MC2_BEAM_DEV bit 2): the beam's two flat ribbons give way to one solid round beam. kTubeRibbons diameter
// ribbons, evenly turned around the axis (the PPC tube's construction, ppc_arcs.h), leave no flat side from any camera direction;
// each is kTubeSpan tube radii half-wide and is shaded in vfx_particle.frag (opaque hot-white core and coloured sheath, additive halo).
inline constexpr unsigned kTubeRibbons = 4;
inline constexpr float kTubeSpan = 2.6f;      // must equal kTubeSpan in vfx_particle.frag (the halo fades to zero at the ribbon edge)
inline constexpr float kTubeRadius = 1.25f;   // inner-beam radius in beam half-widths (its diameter is 1.25x the stock beam)
inline constexpr unsigned kTubeVerts = kTubeRibbons * kSections * 2, kTubeIndices = kTubeRibbons * 18;
struct Tube {
    float position[kTubeVerts][3];
    float color[kTubeVerts][4];
    float uv[kTubeVerts][2];
    unsigned short index[kTubeIndices];
    unsigned numVerts = 0, numIndices = 0;
};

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

// Width in pixels of the cross-section e0..e1 on screen (`mvp` is the column-major GL world-to-clip the island uses, positions
// MC2 world); -1 when an end is behind the near plane.
inline float sectionPx(const float* e0, const float* e1, const float* mvp, float widthPx, float heightPx) {
    auto clip = [&](const float* p, float out[4]) {
        for (int r = 0; r < 4; ++r) out[r] = mvp[r] * p[0] + mvp[4 + r] * p[1] + mvp[8 + r] * p[2] + mvp[12 + r];   // the terrain MVP takes MC2 world
    };
    float c0[4], c1[4];
    clip(e0, c0);
    clip(e1, c1);
    if (!(c0[3] > 1e-3f) || !(c1[3] > 1e-3f)) return -1.0f;
    const float dx = (c0[0] / c0[3] - c1[0] / c1[3]) * 0.5f * widthPx;
    const float dy = (c0[1] / c0[3] - c1[1] / c1[3]) * 0.5f * heightPx;
    return std::sqrt(dx * dx + dy * dy);
}

// Keeps each cross-section at least `minPx` wide on screen: a thinner one is widened to minPx and its energy
// scaled by the ratio, so a distant or edge-on beam fades instead of aliasing. Returns the energy factor (1 = untouched).
inline float clampSection(float* e0, float* e1, const float* mvp, float widthPx, float heightPx, float minPx) {
    const float px = sectionPx(e0, e1, mvp, widthPx, heightPx);
    if (px < 0.0f) return 1.0f;   // behind the near plane: the hardware clips it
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

// Beam axis from the caller's two ribbons (edge as in build()): centre of the first and last cross-section, unit direction `d`,
// the first ribbon's unit side vector `u` and the perpendicular `w` that turns around the axis. False for a beam without length or width.
inline bool beamFrame(float c0[3], float c1[3], float d[3], float u[3], float w[3], float& len, const float edge[2][2][2][3]) {
    float un = 0;
    len = 0;
    for (int a = 0; a < 3; ++a) {
        c0[a] = 0.25f * (edge[0][0][0][a] + edge[0][0][1][a] + edge[1][0][0][a] + edge[1][0][1][a]);
        c1[a] = 0.25f * (edge[0][1][0][a] + edge[0][1][1][a] + edge[1][1][0][a] + edge[1][1][1][a]);
        u[a] = edge[0][0][1][a] - edge[0][0][0][a];
        d[a] = c1[a] - c0[a];
        un += u[a] * u[a];
        len += d[a] * d[a];
    }
    len = std::sqrt(len);
    un = std::sqrt(un);
    if (!(len > 1.0f) || !(un > 1e-4f) || !std::isfinite(len)) return false;
    for (int a = 0; a < 3; ++a) { d[a] /= len; u[a] /= un; }
    w[0] = d[1] * u[2] - d[2] * u[1];
    w[1] = d[2] * u[0] - d[0] * u[2];
    w[2] = d[0] * u[1] - d[1] * u[0];
    return true;
}

// Candidate-look tube, `radius` world units: the opaque inner beam is one radius; each ribbon is kTubeSpan radii half-wide and the
// shader draws the halo out to its edge. The muzzle end is hard (the flash covers it); the far end tapers to the axis over one tube
// radius. Colours are the 0..1 tints (start, end); colour.a is 1 until the bridge marks each ribbon's foreshortening (tubeForeshorten).
inline void buildTube(Tube& t, const float edge[2][2][2][3], const float startRgb[3], const float endRgb[3], float radius) {
    t.numVerts = t.numIndices = 0;
    float c0[3], c1[3], d[3], u[3], w[3], len;
    if (!beamFrame(c0, c1, d, u, w, len, edge) || !(radius > 1e-3f) || !std::isfinite(radius)) return;
    const float cap = std::min(radius, 0.5f * len);
    const float at[kSections] = {0.0f, len - cap, len - 0.45f * cap, len};
    const float taper[kSections] = {1.0f, 1.0f, 0.9f, 0.0f};
    unsigned n = 0;
    for (unsigned r = 0; r < kTubeRibbons; ++r) {
        const float ang = 3.14159265f * static_cast<float>(r) / static_cast<float>(kTubeRibbons), ca = std::cos(ang), sa = std::sin(ang);
        float side[3];
        for (int a = 0; a < 3; ++a) side[a] = u[a] * ca + w[a] * sa;
        for (unsigned s = 0; s < kSections; ++s)
            for (unsigned e = 0; e < 2; ++e, ++n) {
                for (int a = 0; a < 3; ++a) {
                    t.position[n][a] = c0[a] + d[a] * at[s] + side[a] * radius * kTubeSpan * taper[s] * (e ? 1.0f : -1.0f);
                    t.color[n][a] = startRgb[a] + (endRgb[a] - startRgb[a]) * (at[s] / len);
                }
                t.color[n][3] = 1.0f;
                t.uv[n][0] = at[s];
                t.uv[n][1] = e ? 0.999999f : 0.0f;
            }
    }
    unsigned k = 0;
    for (unsigned r = 0; r < kTubeRibbons; ++r)
        for (unsigned s = 0; s + 1 < kSections; ++s) {
            const unsigned short a = static_cast<unsigned short>(r * kSections * 2 + s * 2), b = a + 1, c = a + 2, e = a + 3;
            const unsigned short quad[6] = {a, c, e, a, b, e};
            for (unsigned short q : quad) t.index[k++] = q;
        }
    t.numVerts = n;
    t.numIndices = k;
}

// Candidate-look tube, before the island's axis swizzle: each cross-section's colour.a becomes its ribbon's foreshortening, the
// projected width of the cross-section over the width it has face-on (1 face-on, 0 edge-on). The ribbons are evenly turned around the
// axis, so their squared projected widths sum to a constant and no camera data is needed (`position` = the record's MC2 world
// positions; `mvp` and the viewport as in clampSection). The ribbons depth-test against each other, so one of them survives per
// pixel; the shader places every ribbon's profile by the true distance from the axis and the beam keeps one width from any view.
inline void tubeForeshorten(float* out, const float* position, unsigned numVerts, const float* mvp, float widthPx, float heightPx) {
    static_assert(kTubeRibbons % 2 == 0);
    if (numVerts != kTubeVerts) return;
    for (unsigned s = 0; s < kSections; ++s) {
        float norm = 0;
        for (unsigned r = 0; r < kTubeRibbons; ++r) {
            const unsigned i = r * kSections + s;
            out[i] = std::max(0.0f, sectionPx(position + i * 6, position + i * 6 + 3, mvp, widthPx, heightPx));
            norm += out[i] * out[i];
        }
        norm = std::sqrt(2.0f * norm / static_cast<float>(kTubeRibbons));
        for (unsigned r = 0; r < kTubeRibbons; ++r) out[r * kSections + s] = norm > 1e-6f ? std::clamp(out[r * kSections + s] / norm, 0.0f, 1.0f) : 1.0f;
    }
}

// Candidate look energy flecks (MC2_BEAM_DEV bit 2): small soft HDR sparks strung along the tube, secondary detail under it.
// Stateless: positions come from a hash of (fleck index, seed) and slide along the beam with the sim's scroll phase `ph` (0..1,
// integer multiples only so the 1 -> 0 wrap is seamless); brightness re-rolls in steps of the phase. Each fleck is one quad whose
// four vertices all carry the centre position, the tint and the energy (colour.a); uv is the signed corner times a size factor,
// and vfx_particle.vert expands it into a camera-facing round sprite, so it never reads as a diamond seen edge-on. The quad's
// world half-size and the beam profile ride in `payload`. `radius` is the tube radius.
inline constexpr unsigned kMaxFlecks = 128, kFleckVerts = kMaxFlecks * 4, kFleckIndices = kMaxFlecks * 6;
inline constexpr float kFleckSize = 0.55f;  // quad half-size in tube radii
inline constexpr float kFleckLat = 1.25f;   // sparks straddle the inner beam's edge, this many radii from the axis at most
struct FleckMesh {
    float position[kFleckVerts][3];
    float color[kFleckVerts][4];
    float uv[kFleckVerts][2];
    unsigned short index[kFleckIndices];
    unsigned numVerts = 0, numIndices = 0;
};
// Profile 7 (fleck) with the quad's world half-size in 1/16 units (bits 3..10) and the beam's profile id (bits 11..13).
inline uint32_t fleckPayload(float halfSize, unsigned profile) {
    return 7u | (static_cast<uint32_t>(std::clamp(std::lround(halfSize * 16.0f), 1l, 255l)) << 3) | ((profile & 7u) << 11);
}
inline float fleckHash(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return static_cast<float>(x & 0xffffffu) * (1.0f / 16777216.0f);
}
inline void buildFlecks(FleckMesh& m, const float edge[2][2][2][3], const float startRgb[3], const float endRgb[3], float ph, uint32_t seed, float radius) {
    m.numVerts = m.numIndices = 0;
    float c0[3], c1[3], d[3], u[3], w[3], len;
    if (!beamFrame(c0, c1, d, u, w, len, edge) || !(radius > 1e-3f) || !std::isfinite(radius)) return;
    const unsigned count = std::min(kMaxFlecks, std::max(16u, static_cast<unsigned>(len / (0.8f * radius))));
    const uint32_t step = static_cast<uint32_t>(ph * 48.0f);
    const float corner[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    unsigned n = 0, k = 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t h = seed * 2654435761u + i * 40503u;
        float t = fleckHash(h + 1u) + (1.0f + static_cast<float>(i % 3u)) * ph;   // three speeds along the beam
        t -= std::floor(t);
        const float flick = fleckHash(h * 31u + step * 7919u);
        const float energy = 0.6f * (0.35f + 0.65f * flick) * (0.5f + fleckHash(h + 3u));
        const float lat = (fleckHash(h + 5u) - 0.5f) * 2.0f * kFleckLat * radius, ang = 6.2831853f * fleckHash(h + 6u);
        const float scale = 0.7f + 0.7f * fleckHash(h + 7u);   // slight size variation
        float ctr[3], rgb[3];
        for (int a = 0; a < 3; ++a) {
            ctr[a] = c0[a] + d[a] * (t * len) + (u[a] * std::cos(ang) + w[a] * std::sin(ang)) * lat;
            rgb[a] = startRgb[a] + (endRgb[a] - startRgb[a]) * t;
        }
        for (unsigned e = 0; e < 4; ++e, ++n) {
            for (int a = 0; a < 3; ++a) { m.position[n][a] = ctr[a]; m.color[n][a] = rgb[a]; }
            m.color[n][3] = energy;
            m.uv[n][0] = corner[e][0] * scale;
            m.uv[n][1] = corner[e][1] * scale;
        }
        const unsigned short quad[6] = {static_cast<unsigned short>(n - 4), static_cast<unsigned short>(n - 2), static_cast<unsigned short>(n - 1),
            static_cast<unsigned short>(n - 4), static_cast<unsigned short>(n - 3), static_cast<unsigned short>(n - 1)};
        for (unsigned short q : quad) m.index[k++] = q;
    }
    m.numVerts = n;
    m.numIndices = k;
}
}  // namespace mc2::beam_vfx
