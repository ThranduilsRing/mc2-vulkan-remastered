// terrain_amplify.h -- TERRAIN-AMPLIFY-LAB (gate MC2_TERRAIN_AMPLIFY, default 0 = off, picture identical): erosion-like detail between the
// original height samples, made ONCE at map load on the CPU into the 4x visual height bake. H_drawn = H_visual + amp * D'.
//   D  = phasor noise (Tricard et al. 2019, "Procedural Phasor Noise"; the 2023 terrain-enhancement paper applies it to terrain): a sum of
//        Gabor kernels per jittered grid cell whose wave vector is PERPENDICULAR to the downhill direction, so stripes (gullies) run down the
//        slope; the profile |sin(phase)| - 2/pi turns the stripes into V-shaped channels between rounded ridges. Own code from the method.
//   D' = D minus the triangle interpolation of its own values at the original (coarse) samples: zero at every original height sample.
//   amp = slope ramp x flow-accumulation boost x distance-from-standable-ground fade x water fade x map-edge fade. Zero where the relief
//        keep-out is set (passable ground, roads, cement, buildings, trees) and fading in over a few cells, so units never float or sink.
// RENDER-ONLY: reads the gameplay heights, writes the visual grid; sim, pathing, picking and collision never see it. Pure, header-only;
// doctest in tests/unit/test_terrain_amplify.cpp.
#ifndef MC2_TERRAIN_AMPLIFY_H
#define MC2_TERRAIN_AMPLIFY_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <thread>
#include <vector>

namespace mc2terrain::amplify {

struct Params {
    float amplitudeWu = 22.0f;       // gully depth scale, world units (1 wu = 0.2 m); only reached on steep, non-standable ground
    float wavelengthPx = 4.0f;       // gully spacing in fine cells (32 wu each): 4 = 128 wu = 25 m. The mesh cannot show less than 2.
    float slopeLo = 0.30f, slopeHi = 0.80f;       // rise/run where the detail starts / is full
    float keepFadeLo = 0.4f, keepFadeHi = 1.6f;   // distance in fine cells from the nearest standable cell
    float waterFadeLo = 6.0f, waterFadeHi = 30.0f; // wu above the waterline
    int edgeCoarse = 3;              // zero within this many coarse cells of the map border
    uint32_t seed = 0x9E3779B1u;
};

struct Maps {   // V x V each (flow is the coarse flow upsampled), for the pictures and the shader-side checks
    std::vector<float> slope, curvature, flow, amp, detail;
};

struct Stats {
    float maxAbsDetail = 0.0f;       // over the whole grid, wu
    float maxAbsOnKeepOut = 0.0f;    // over vertices whose four cells are all standable, wu
    float maxAbsAtNodes = 0.0f;      // at the original samples, wu (must be 0)
    size_t active = 0;               // vertices with amp > 0
};

inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
inline float hash01(uint32_t x) { return static_cast<float>(hash32(x) >> 8) * (1.0f / 16777216.0f); }
inline float smooth01(float lo, float hi, float x) {
    const float t = std::clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// D8 flow accumulation on the original grid (mapSide^2), returned as log-scaled 0..1.
inline std::vector<float> flowAccumulation(std::span<const float> h, int side) {
    const size_t n = static_cast<size_t>(side) * side;
    std::vector<uint32_t> order(n);
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return h[a] > h[b]; });
    std::vector<float> area(n, 1.0f);
    for (uint32_t i : order) {
        const int x = static_cast<int>(i % side), y = static_cast<int>(i / side);
        float best = 0.0f; int bx = -1, by = -1;
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dy) continue;
            const int nx = x + dx, ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= side || ny >= side) continue;
            const float drop = (h[i] - h[static_cast<size_t>(ny) * side + nx]) / ((dx && dy) ? 1.4142f : 1.0f);
            if (drop > best) { best = drop; bx = nx; by = ny; }
        }
        if (bx >= 0) area[static_cast<size_t>(by) * side + bx] += area[i];
    }
    float mx = 1.0f;
    for (float a : area) mx = std::max(mx, a);
    const float inv = mx > 1.0f ? 1.0f / std::log(mx) : 0.0f;
    for (float& a : area) a = std::log(a) * inv;
    return area;
}

// Chamfer (3-4) distance, in cells, from each cell to the nearest cell with keep != 0.
inline std::vector<float> keepDistance(std::span<const uint8_t> keep, int side) {
    const float big = 1e6f;
    std::vector<float> d(keep.size());
    for (size_t i = 0; i < keep.size(); ++i) d[i] = keep[i] ? 0.0f : big;
    auto at = [&](int x, int y) -> float& { return d[static_cast<size_t>(y) * side + x]; };
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        float v = at(x, y);
        if (x > 0) v = std::min(v, at(x - 1, y) + 1.0f);
        if (y > 0) { v = std::min(v, at(x, y - 1) + 1.0f); if (x > 0) v = std::min(v, at(x - 1, y - 1) + 1.4142f); if (x + 1 < side) v = std::min(v, at(x + 1, y - 1) + 1.4142f); }
        at(x, y) = v;
    }
    for (int y = side - 1; y >= 0; --y) for (int x = side - 1; x >= 0; --x) {
        float v = at(x, y);
        if (x + 1 < side) v = std::min(v, at(x + 1, y) + 1.0f);
        if (y + 1 < side) { v = std::min(v, at(x, y + 1) + 1.0f); if (x + 1 < side) v = std::min(v, at(x + 1, y + 1) + 1.4142f); if (x > 0) v = std::min(v, at(x - 1, y + 1) + 1.4142f); }
        at(x, y) = v;
    }
    return d;
}

// Triangle interpolation of the node values at fine vertex (fx, fy), the same split as the vertex shader's hiresSurfaceHeight.
inline float nodeInterp(const std::vector<float>& f, int V, int mapSide, int fx, int fy) {
    const int cx = std::min(fx / 4, mapSide - 2), cy = std::min(fy / 4, mapSide - 2);
    const float u = static_cast<float>(fx - cx * 4) * 0.25f, v = static_cast<float>(fy - cy * 4) * 0.25f;
    auto n = [&](int x, int y) { return f[static_cast<size_t>(y * 4) * V + static_cast<size_t>(x * 4)]; };
    const float h00 = n(cx, cy), h10 = n(cx + 1, cy), h01 = n(cx, cy + 1), h11 = n(cx + 1, cy + 1);
    return v >= u ? h00 + (h11 - h01) * u + (h01 - h00) * v : h00 + (h10 - h00) * u + (h11 - h10) * v;
}

// fine: V x V (V = (mapSide - 1) * 4 + 1) visual heights, edited in place. coarse: mapSide^2 game heights. keep: keepSide^2 (= V - 1)
// relief keep-out cells (1 = something to stand on). Returns false (fine untouched) on a size mismatch or no keep-out.
inline bool apply(std::vector<float>& fine, int V, std::span<const float> coarse, int mapSide, std::span<const uint8_t> keep, int keepSide,
                  float waterElev, const Params& P, float strength, Maps* maps = nullptr, Stats* stats = nullptr) {
    if (mapSide < 4 || V != (mapSide - 1) * 4 + 1 || fine.size() != static_cast<size_t>(V) * V || coarse.size() != static_cast<size_t>(mapSide) * mapSide ||
        keepSide != V - 1 || keep.size() != static_cast<size_t>(keepSide) * keepSide || strength <= 0.0f)
        return false;
    const size_t N = static_cast<size_t>(V) * V;
    auto H = [&](int x, int y) { return fine[static_cast<size_t>(std::clamp(y, 0, V - 1)) * V + std::clamp(x, 0, V - 1)]; };
    // Gradient (rise per wu, uphill) and curvature of the base surface; box-blurred gradient gives a coherent slope direction.
    std::vector<float> gx(N), gy(N), curv(N), slope(N);
    for (int y = 0; y < V; ++y) for (int x = 0; x < V; ++x) {
        const size_t i = static_cast<size_t>(y) * V + x;
        gx[i] = (H(x + 1, y) - H(x - 1, y)) / 64.0f;
        gy[i] = (H(x, y + 1) - H(x, y - 1)) / 64.0f;
        curv[i] = (H(x + 1, y) + H(x - 1, y) + H(x, y + 1) + H(x, y - 1) - 4.0f * H(x, y)) / (32.0f * 32.0f);
    }
    auto blur = [&](std::vector<float>& a, int r) {
        std::vector<float> t(N);
        for (int y = 0; y < V; ++y) for (int x = 0; x < V; ++x) {
            float s = 0; int c = 0;
            for (int k = -r; k <= r; ++k) { const int xx = x + k; if (xx >= 0 && xx < V) { s += a[static_cast<size_t>(y) * V + xx]; ++c; } }
            t[static_cast<size_t>(y) * V + x] = s / c;
        }
        for (int y = 0; y < V; ++y) for (int x = 0; x < V; ++x) {
            float s = 0; int c = 0;
            for (int k = -r; k <= r; ++k) { const int yy = y + k; if (yy >= 0 && yy < V) { s += t[static_cast<size_t>(yy) * V + x]; ++c; } }
            a[static_cast<size_t>(y) * V + x] = s / c;
        }
    };
    blur(gx, 3); blur(gy, 3);
    for (size_t i = 0; i < N; ++i) slope[i] = std::sqrt(gx[i] * gx[i] + gy[i] * gy[i]);
    const std::vector<float> flowC = flowAccumulation(coarse, mapSide);
    const std::vector<float> dist = keepDistance(keep, keepSide);
    // amp per vertex.
    std::vector<float> amp(N, 0.0f), flowF(N, 0.0f);
    const int edgePx = P.edgeCoarse * 4;
    size_t active = 0;
    for (int y = 0; y < V; ++y) for (int x = 0; x < V; ++x) {
        const size_t i = static_cast<size_t>(y) * V + x;
        const float fcx = static_cast<float>(x) * 0.25f, fcy = static_cast<float>(y) * 0.25f;
        const int cx = std::min(static_cast<int>(fcx), mapSide - 2), cy = std::min(static_cast<int>(fcy), mapSide - 2);
        const float u = fcx - cx, v = fcy - cy;
        auto fc = [&](int a, int b) { return flowC[static_cast<size_t>(b) * mapSide + a]; };
        flowF[i] = (fc(cx, cy) * (1 - u) + fc(cx + 1, cy) * u) * (1 - v) + (fc(cx, cy + 1) * (1 - u) + fc(cx + 1, cy + 1) * u) * v;
        float dv = 1e6f;   // the four cells that touch this vertex
        for (int dy = -1; dy <= 0; ++dy) for (int dx = -1; dx <= 0; ++dx) {
            const int cxx = x + dx, cyy = y + dy;
            if (cxx >= 0 && cyy >= 0 && cxx < keepSide && cyy < keepSide) dv = std::min(dv, dist[static_cast<size_t>(cyy) * keepSide + cxx]);
        }
        const int e = std::min(std::min(x, y), std::min(V - 1 - x, V - 1 - y));
        float a = smooth01(P.keepFadeLo, P.keepFadeHi, dv) * smooth01(P.slopeLo, P.slopeHi, slope[i]) *
                  smooth01(waterElev + P.waterFadeLo, waterElev + P.waterFadeHi, H(x, y)) *
                  std::clamp(static_cast<float>(e - edgePx) * 0.125f, 0.0f, 1.0f);
        a *= 0.55f + 0.45f * flowF[i];
        amp[i] = a * std::min(strength, 4.0f) * P.amplitudeWu;
        active += amp[i] > 0.0f;
    }
    // Kernel grid: one Gabor kernel per Cc x Cc cell, wave vector across the downhill direction.
    const int Cc = std::max(2, static_cast<int>(std::lround(P.wavelengthPx * 0.75f)));
    const int KC = V / Cc + 3;
    struct Kern { float px, py, kx, ky, ph; };
    std::vector<Kern> kern(static_cast<size_t>(KC) * KC);
    const float F = 1.0f / std::max(P.wavelengthPx, 2.0f);
    for (int j = 0; j < KC; ++j) for (int i = 0; i < KC; ++i) {
        const uint32_t h0 = P.seed ^ hash32(static_cast<uint32_t>(i + 977 * j + 1));
        Kern k{(i - 1 + hash01(h0)) * Cc, (j - 1 + hash01(h0 ^ 0x68bc21ebu)) * Cc, 0, 0, hash01(h0 ^ 0x02e5be93u) * 6.2831853f};
        const int sx = std::clamp(static_cast<int>(k.px), 0, V - 1), sy = std::clamp(static_cast<int>(k.py), 0, V - 1);
        float dx = gx[static_cast<size_t>(sy) * V + sx], dy = gy[static_cast<size_t>(sy) * V + sx];
        const float m = std::sqrt(dx * dx + dy * dy);
        if (m < 1e-4f) { const float a = hash01(h0 ^ 0x1b873593u) * 6.2831853f; dx = std::cos(a); dy = std::sin(a); }
        else { dx /= m; dy /= m; }
        k.kx = -dy * F; k.ky = dx * F;
        kern[static_cast<size_t>(j) * KC + i] = k;
    }
    const float sig = 1.0f / (static_cast<float>(Cc) * 0.9f);
    auto d0At = [&](int x, int y) {
        const int ci = x / Cc + 1, cj = y / Cc + 1;
        float re = 0, im = 0;
        for (int j = cj - 1; j <= cj + 1; ++j) for (int i = ci - 1; i <= ci + 1; ++i) {
            const Kern& k = kern[static_cast<size_t>(std::clamp(j, 0, KC - 1)) * KC + std::clamp(i, 0, KC - 1)];
            const float rx = static_cast<float>(x) - k.px, ry = static_cast<float>(y) - k.py;
            const float w = std::exp(-3.14159265f * (rx * rx + ry * ry) * sig * sig);
            const float ph = 6.2831853f * (k.kx * rx + k.ky * ry) + k.ph;
            re += w * std::cos(ph); im += w * std::sin(ph);
        }
        const float phase = std::atan2(im, re);
        return std::fabs(std::sin(phase)) - 0.63662f;   // zero-mean V channels, rounded crests
    };
    // D0 at every needed vertex: all with amp > 0, and every original sample whose coarse quads hold one.
    std::vector<float> d0(N, 0.0f);
    std::vector<uint8_t> need(N, 0);
    for (int y = 0; y < V; ++y) for (int x = 0; x < V; ++x) if (amp[static_cast<size_t>(y) * V + x] > 0.0f) {
        need[static_cast<size_t>(y) * V + x] = 1;
        const int cx = std::min(x / 4, mapSide - 2), cy = std::min(y / 4, mapSide - 2);
        for (int b = 0; b <= 1; ++b) for (int a = 0; a <= 1; ++a) need[static_cast<size_t>((cy + b) * 4) * V + static_cast<size_t>((cx + a) * 4)] = 1;
    }
    const unsigned nth = std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 8u);
    auto run = [&](auto&& fn) {
        std::vector<std::thread> th;
        for (unsigned t = 0; t < nth; ++t) th.emplace_back([&, t] { for (int y = static_cast<int>(t); y < V; y += static_cast<int>(nth)) fn(y); });
        for (auto& t : th) t.join();
    };
    run([&](int y) { for (int x = 0; x < V; ++x) if (need[static_cast<size_t>(y) * V + x]) d0[static_cast<size_t>(y) * V + x] = d0At(x, y); });
    // D' = amp * (D0 - interpolation of D0 at the original samples).
    std::vector<float> det(N, 0.0f);
    Stats st;
    for (int y = 0; y < V; ++y) for (int x = 0; x < V; ++x) {
        const size_t i = static_cast<size_t>(y) * V + x;
        if (amp[i] <= 0.0f) continue;
        det[i] = amp[i] * (d0[i] - nodeInterp(d0, V, mapSide, x, y));
    }
    for (int y = 0; y < V; ++y) for (int x = 0; x < V; ++x) {
        const size_t i = static_cast<size_t>(y) * V + x;
        fine[i] += det[i];
        const float a = std::fabs(det[i]);
        st.maxAbsDetail = std::max(st.maxAbsDetail, a);
        if ((x % 4) == 0 && (y % 4) == 0) st.maxAbsAtNodes = std::max(st.maxAbsAtNodes, a);
        bool allKeep = true;
        for (int dy = -1; dy <= 0 && allKeep; ++dy) for (int dx = -1; dx <= 0; ++dx) {
            const int cxx = x + dx, cyy = y + dy;
            if (cxx >= 0 && cyy >= 0 && cxx < keepSide && cyy < keepSide && !keep[static_cast<size_t>(cyy) * keepSide + cxx]) { allKeep = false; break; }
        }
        if (allKeep) st.maxAbsOnKeepOut = std::max(st.maxAbsOnKeepOut, a);
    }
    st.active = active;
    if (stats) *stats = st;
    if (maps) { maps->slope = std::move(slope); maps->curvature = std::move(curv); maps->flow = std::move(flowF); maps->amp = std::move(amp); maps->detail = std::move(det); }
    return true;
}


// Stored water amount per visual cell: stochastic multiple-flow accumulation (each cell splits its catchment among its lower neighbours in proportion to
// (drop/distance)^1.3 with a per-cell random weight, so channels do not run parallel). out[i] = log2(catchment in cells), V*V floats.
inline void flowAccumulation(const float* h, int V, float* out) {
    const size_t n = static_cast<size_t>(V) * static_cast<size_t>(V);
    std::vector<uint32_t> order(n);
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return h[a] > h[b]; });
    std::vector<float> area(n, 1.0f);
    for (uint32_t id : order) {
        const int x = static_cast<int>(id % V), y = static_cast<int>(id / V);
        float w[8]; uint32_t t[8]; int m = 0; float sum = 0.0f;
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dy) continue;
            const int nx = x + dx, ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= V || ny >= V) continue;
            const uint32_t nid = static_cast<uint32_t>(ny * V + nx);
            const float drop = h[id] - h[nid];
            if (drop <= 0.0f) continue;
            uint32_t k = id * 2654435761u + static_cast<uint32_t>((dy + 1) * 3 + dx + 1) * 40503u; k ^= k >> 15; k *= 2246822519u; k ^= k >> 13;
            const float jit = 0.4f + 1.2f * static_cast<float>(k & 1023u) / 1023.0f;
            const float dist = (dx && dy) ? 1.4142f : 1.0f;
            w[m] = std::pow(drop / dist, 1.3f) * jit; t[m] = nid; sum += w[m]; ++m;
        }
        if (m == 0 || sum <= 0.0f) continue;
        for (int i = 0; i < m; ++i) area[t[i]] += area[id] * w[i] / sum;
    }
    for (size_t i = 0; i < n; ++i) out[i] = std::log2(area[i]);
}


// Eroded 4 wu height (int16 delta, 1/2048 wu, M = (mapSide-1)*32+1 points a side, stored per map): filled at mission load, copied into the visual-height buffer.
struct ErosionPlane { std::vector<int16_t> d; std::vector<uint8_t> ao; int side = 0; uint64_t version = 0; float unit = 1.0f / 2048.0f; bool vertical = false; };   // ao: baked hollow darkening (255 = open) per 4 wu point
inline ErosionPlane& erosionPlane() { static ErosionPlane p; return p; }

// Hollow darkening baked from the final 4 wu heights (visual 32 wu height, bilinear, + the stored detail): the part of the height below its 8 wu and
// 24 wu box average, so a gully floor is dark and a ridge is open; a plane or a plain slope stays at 1. ep.d must be filled (M x M, M = (mapSide-1)*32+1);
// vis is the V x V visual height, V = (mapSide-1)*4+1. Shared by the game's loader (mclib/terrain_init.cpp) and the toy scene.
inline void bakeHollowAO(ErosionPlane& ep, const float* vis, int V, int mapSide) {
	const int M = (mapSide - 1) * 32 + 1;
	if (!vis || V != (mapSide - 1) * 4 + 1 || ep.d.size() != static_cast<size_t>(M) * M) return;
			const size_t n = static_cast<size_t>(M) * M;
			std::vector<float> H(n), T(n), B(n), occ(n, 0.0f);
			for (int y = 0; y < M; ++y) {
				const float fy = std::min(y / 8.0f, V - 1.001f); const int iy = static_cast<int>(fy); const float ay = fy - iy;
				for (int x = 0; x < M; ++x) {
	const float fx = std::min(x / 8.0f, V - 1.001f); const int ix = static_cast<int>(fx); const float ax = fx - ix;
	const float* r0 = vis + static_cast<size_t>(iy) * V + ix; const float* r1 = r0 + V;
	H[static_cast<size_t>(y) * M + x] = (r0[0] * (1 - ax) + r0[1] * ax) * (1 - ay) + (r1[0] * (1 - ax) + r1[1] * ax) * ay + ep.d[static_cast<size_t>(y) * M + x] * ep.unit;
				}
			}
			const auto box = [&](const std::vector<float>& in, std::vector<float>& out, int r, bool alongX) {
				const int len = M, lines = M;
				for (int l = 0; l < lines; ++l) {
	const auto at = [&](int i) { i = std::clamp(i, 0, len - 1); return alongX ? in[static_cast<size_t>(l) * M + i] : in[static_cast<size_t>(i) * M + l]; };
	double sum = 0; for (int i = -r; i <= r; ++i) sum += at(i);
	for (int i = 0; i < len; ++i) { (alongX ? out[static_cast<size_t>(l) * M + i] : out[static_cast<size_t>(i) * M + l]) = static_cast<float>(sum / (2 * r + 1)); sum += at(i + r + 1) - at(i - r); }
				}
			};
			for (const int r : {2, 6}) {
				box(H, T, r, true); box(T, B, r, false);
				const float wgt = r == 2 ? 0.6f : 0.4f, scale = 1.0f / (static_cast<float>(r) * 4.0f * 0.75f);
				for (size_t i = 0; i < n; ++i) occ[i] += wgt * std::clamp((B[i] - H[i]) * scale, 0.0f, 1.0f);
			}
			ep.ao.resize(n);
			for (size_t i = 0; i < n; ++i) ep.ao[i] = static_cast<uint8_t>(std::lround(255.0f * (1.0f - 0.6f * occ[i])));
}

}  // namespace mc2terrain::amplify

#endif
