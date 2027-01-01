#include "terrain_surface_cook.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <mdspan>
#include <limits>
#include <memory>
#include <thread>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace mc2terrain {
void setCurrentThreadBelowNormal() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}

struct EarlyCookSlot::State {
    std::atomic<bool> cancel{false};
    std::optional<EarlyCookResult> result;   // written by the thread before it ends, read after the join
    std::thread thread;
};

EarlyCookSlot::EarlyCookSlot() = default;
EarlyCookSlot::~EarlyCookSlot() { abandon(); }

void EarlyCookSlot::start(Job job) {
    abandon();
    auto state = std::make_unique<State>();
    State* raw = state.get();
    state->thread = std::thread([raw, job = std::move(job)] {
        setCurrentThreadBelowNormal();
        raw->result = job(raw->cancel);
    });
    state_ = std::move(state);
}

std::optional<EarlyCookResult> EarlyCookSlot::take(uint64_t key) {
    if (!state_) return {};
    const auto state = std::move(state_);
    state->thread.join();
    if (key == 0 || !state->result || state->result->key != key || state->cancel.load()) return {};
    return std::move(state->result);
}

void EarlyCookSlot::abandon() {
    if (!state_) return;
    state_->cancel.store(true);
    state_->thread.join();
    state_.reset();
}

std::array<float, 6> terrainPatchHeightErrors(std::span<const float> heights, uint32_t side,
    uint32_t originX, uint32_t originY, uint32_t quadsX, uint32_t quadsY) {
    std::array<float, 6> errors;
    errors.fill(std::numeric_limits<float>::infinity());
    errors[0] = 0;
    if (!side || heights.size() != static_cast<size_t>(side) * side || originX >= side || originY >= side
        || !quadsX || !quadsY || quadsX >= side - originX || quadsY >= side - originY) return errors;
    constexpr uint32_t strides[] = {1, 2, 4, 5, 10, 20};
    const auto h = [&](uint32_t x, uint32_t y) { return heights[originX + x + static_cast<size_t>(originY + y) * side]; };
    for (size_t level = 1; level < errors.size(); ++level) {
        const auto step = strides[level];
        if (quadsX % step || quadsY % step) continue;
        float error = 0;
        for (uint32_t y = 0; y <= quadsY; ++y) for (uint32_t x = 0; x <= quadsX; ++x) {
            const uint32_t x0 = std::min(x / step * step, quadsX - step);
            const uint32_t y0 = std::min(y / step * step, quadsY - step);
            const float u = static_cast<float>(x - x0) / step, v = static_cast<float>(y - y0) / step;
            const float tl = h(x0, y0), br = h(x0 + step, y0 + step);
            const float coarse = u >= v ? tl + u * (h(x0 + step, y0) - tl) + v * (br - h(x0 + step, y0))
                : tl + v * (h(x0, y0 + step) - tl) + u * (br - h(x0, y0 + step));
            error = std::max(error, std::abs(h(x, y) - coarse));
        }
        // Both meshes use the same diagonal slope; their overlay vertices are grid
        // vertices, where the extrema of their piecewise linear difference occur.
        errors[level] = error;
    }
    return errors;
}
namespace {
bool sizeOk(uint32_t w, uint32_t h) {
    return w > 0 && h > 0 && w <= SurfaceAsset::kMaxSide && h <= SurfaceAsset::kMaxSide;
}
float mix(float a, float b, float t) { return a * (1.0f - t) + b * t; }
SurfaceColor mixColor(const SurfaceColor& a, const SurfaceColor& b, float t) {
    return {mix(a[0], b[0], t), mix(a[1], b[1], t), mix(a[2], b[2], t), 1};
}
const std::array<float, 256>& srgbTable() {
    static const auto table = [] {
        std::array<float, 256> values{};
        for (size_t i = 0; i < values.size(); ++i) {
            const float v = static_cast<float>(i) / 255.0f;
            values[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    return table;
}
SurfaceColor sourceColor(const SurfaceCookInput& in, size_t pixel) {
    if (in.rgba.empty()) return in.color[pixel];
    const auto* p = in.rgba.data() + pixel * 4;
    if (in.srgb) { const auto& table = srgbTable(); return {table[p[0]], table[p[1]], table[p[2]], 1}; }
    return {static_cast<float>(p[0]) / 255.0f, static_cast<float>(p[1]) / 255.0f, static_cast<float>(p[2]) / 255.0f, 1};
}
SurfaceColor colorAt(const SurfaceCookInput& in, float u, float v) {
    // Clamp texel addresses, not coordinates: matches Vulkan LINEAR/CLAMP_TO_EDGE at the borders.
    const float px = u * static_cast<float>(in.colorWidth) - 0.5f, py = v * static_cast<float>(in.colorHeight) - 0.5f;
    const int x = static_cast<int>(std::floor(px)), y = static_cast<int>(std::floor(py));
    auto at = [&](int xx, int yy) {
        return sourceColor(in, static_cast<size_t>(std::clamp(yy, 0, static_cast<int>(in.colorHeight) - 1)) * in.colorWidth +
                               static_cast<size_t>(std::clamp(xx, 0, static_cast<int>(in.colorWidth) - 1)));
    };
    return mixColor(mixColor(at(x, y), at(x + 1, y), px - static_cast<float>(x)),
                    mixColor(at(x, y + 1), at(x + 1, y + 1), px - static_cast<float>(x)), py - static_cast<float>(y));
}

constexpr float kBlur = 0.0020f, kDiag = kBlur * 0.707f;
constexpr float kOffsets[9][2] = {{0,0}, {kBlur,0}, {-kBlur,0}, {0,kBlur}, {0,-kBlur},
                                 {kDiag,kDiag}, {-kDiag,kDiag}, {kDiag,-kDiag}, {-kDiag,-kDiag}};
struct AxisSample { uint32_t lo, hi; float t; };
using AxisSamples = std::array<AxisSample, 9>;
AxisSamples axisSamples(float uv, uint32_t extent, size_t axis, bool sharp) {
    AxisSamples samples{};
    for (size_t k = 0; k < samples.size(); ++k) {
        const float p = (uv + (sharp ? 0.0f : kOffsets[k][axis])) * static_cast<float>(extent) - 0.5f;
        const int i = static_cast<int>(std::floor(p));
        samples[k] = {static_cast<uint32_t>(std::clamp(i, 0, static_cast<int>(extent) - 1)),
                      static_cast<uint32_t>(std::clamp(i + 1, 0, static_cast<int>(extent) - 1)), p - static_cast<float>(i)};
    }
    return samples;
}

// Raster cooks reuse axis addresses/weights across rows. SSE2 is the x64 baseline;
// each lane retains the scalar evaluator's operation order, without changing the filter.
SurfaceColor filteredColor(const SurfaceCookInput& in, const AxisSamples& xs, const AxisSamples& ys) {
#if defined(_M_X64) || defined(__SSE2__)
    const auto at = [&](size_t pixel) {
        if (in.rgba.empty()) return _mm_loadu_ps(in.color.data()[pixel].data());
        if (in.srgb) { const auto c = sourceColor(in, pixel); return _mm_loadu_ps(c.data()); }
        uint32_t rgba = 0;
        std::memcpy(&rgba, in.rgba.data() + pixel * 4, 4);
        auto bytes = _mm_cvtsi32_si128(static_cast<int>(rgba));
        bytes = _mm_unpacklo_epi8(bytes, _mm_setzero_si128());
        bytes = _mm_unpacklo_epi16(bytes, _mm_setzero_si128());
        return _mm_div_ps(_mm_cvtepi32_ps(bytes), _mm_set1_ps(255.0f));
    };
    const auto blend = [](__m128 a, __m128 b, float t) {
        return _mm_add_ps(_mm_mul_ps(a, _mm_set1_ps(1.0f - t)), _mm_mul_ps(b, _mm_set1_ps(t)));
    };
    auto sum = _mm_setzero_ps();
    for (size_t k = 0; k < xs.size(); ++k) {
        const auto& x = xs[k]; const auto& y = ys[k];
        const size_t a = static_cast<size_t>(y.lo) * in.colorWidth, b = static_cast<size_t>(y.hi) * in.colorWidth;
        const auto c = blend(blend(at(a + x.lo), at(a + x.hi), x.t),
                             blend(at(b + x.lo), at(b + x.hi), x.t), y.t);
        sum = _mm_add_ps(sum, c);
    }
    SurfaceColor result;
    _mm_storeu_ps(result.data(), _mm_div_ps(sum, _mm_set1_ps(9.0f)));
    result[3] = 1;
    return result;
#else
    SurfaceColor result{0,0,0,1};
    for (size_t k = 0; k < xs.size(); ++k) {
        const auto& x = xs[k]; const auto& y = ys[k];
        const size_t a = static_cast<size_t>(y.lo) * in.colorWidth, b = static_cast<size_t>(y.hi) * in.colorWidth;
        const auto c = mixColor(mixColor(sourceColor(in,a+x.lo),sourceColor(in,a+x.hi),x.t),
                                mixColor(sourceColor(in,b+x.lo),sourceColor(in,b+x.hi),x.t),y.t);
        for (size_t n=0;n<3;++n) result[n] += c[n];
    }
    for (size_t n=0;n<3;++n) result[n] /= 9.0f;
    return result;
#endif
}
float catmull(float t, float a, float b, float c, float d) {
    return 0.5f * ((2.0f * b) + (-a + c) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t * t +
                   (-a + 3.0f * b - 3.0f * c + d) * t * t * t);
}
float shoreAt(const SurfaceCookInput& in, float u, float v) {
    const float px = u * static_cast<float>(in.shoreWidth - 1), py = v * static_cast<float>(in.shoreHeight - 1);
    const int x = static_cast<int>(std::floor(px)), y = static_cast<int>(std::floor(py));
    float cols[4];
    for (int row = 0; row < 4; ++row) {
        float r[4];
        for (int col = 0; col < 4; ++col)
            r[col] = in.shore[static_cast<size_t>(std::clamp(y - 1 + row, 0, static_cast<int>(in.shoreHeight) - 1)) * in.shoreWidth +
                              static_cast<size_t>(std::clamp(x - 1 + col, 0, static_cast<int>(in.shoreWidth) - 1))];
        cols[row] = catmull(px - static_cast<float>(x), r[0], r[1], r[2], r[3]);
    }
    return catmull(py - static_cast<float>(y), cols[0], cols[1], cols[2], cols[3]);
}
float waterPaint(const SurfaceColor& c) {
    const float t = std::clamp((std::min(c[1], c[2]) - c[0]) / 0.08f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
void hashWord(uint64_t& hash, uint32_t word) {
    const uint8_t bytes[] = {static_cast<uint8_t>(word), static_cast<uint8_t>(word >> 8), static_cast<uint8_t>(word >> 16), static_cast<uint8_t>(word >> 24)};
    hash = surfaceHash(bytes, hash);
}
} // namespace

std::vector<SurfaceColor> surfaceColorsFromRgba(std::span<const uint8_t> rgba, bool srgb) {
    if (rgba.empty() || rgba.size() % 4 != 0 || rgba.size() / 4 > static_cast<uint64_t>(SurfaceAsset::kMaxSide) * SurfaceAsset::kMaxSide)
        return {};
    std::vector<SurfaceColor> colors(rgba.size() / 4);
    for (size_t i = 0; i < colors.size(); ++i) {
        for (size_t c = 0; c < 3; ++c) {
            const float v = static_cast<float>(rgba[i * 4 + c]) / 255.0f;
            colors[i][c] = !srgb ? v : v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        colors[i][3] = 1;
    }
    return colors;
}

bool validSurfaceCookInput(const SurfaceCookInput& in) {
    const uint64_t pixels = static_cast<uint64_t>(in.colorWidth) * in.colorHeight;
    const bool bytes = !in.rgba.empty();
    if (in.colorWidth == 0 || in.colorHeight == 0 || in.colorWidth > SurfaceCookInput::kMaxSourceSide ||
        in.colorHeight > SurfaceCookInput::kMaxSourceSide || !sizeOk(in.outputWidth, in.outputHeight) ||
        (bytes ? !in.color.empty() || in.rgba.size() != pixels * 4 : in.color.size() != pixels) || !std::isfinite(in.topLeftX) ||
        !std::isfinite(in.topLeftY) || !std::isfinite(in.worldSpan) || in.worldSpan <= 0 ||
        !std::isfinite(in.waterElevation)) return false;
    for (const auto& color : in.color)
        for (float c : color) if (!std::isfinite(c) || c < 0 || c > 1) return false;
    if (in.followCoast) {
        if (!sizeOk(in.shoreWidth, in.shoreHeight) || in.shoreWidth < 2 || in.shoreHeight < 2 ||
            in.shore.size() != static_cast<uint64_t>(in.shoreWidth) * in.shoreHeight) return false;
        for (float b : in.shoreBounds) if (!std::isfinite(b)) return false;
        if (in.shoreBounds[2] <= 0 || in.shoreBounds[3] <= 0) return false;
        for (float h : in.shore) if (!std::isfinite(h)) return false;
    }
    return true;
}

uint64_t surfaceCookSourceHash(const SurfaceCookInput& in) {
    if (!validSurfaceCookInput(in)) return 0;
    uint64_t hash = 14695981039346656037ull;
    for (uint32_t word : {SurfaceAsset::kEvaluator, in.colorWidth, in.colorHeight, in.outputWidth, in.outputHeight,
                          static_cast<uint32_t>(in.followCoast), static_cast<uint32_t>(in.staticBreakup)}) hashWord(hash, word);
    for (float value : {in.topLeftX, in.topLeftY, in.worldSpan}) hashWord(hash, std::bit_cast<uint32_t>(value));
    if (in.sharp) hashWord(hash, 0x50524853u); // only then: every blurred cook keeps its key
    if (!in.rgba.empty()) {
        hashWord(hash, 0x41424752u); // RGBA byte source, distinct from a caller's linear float source
        hashWord(hash, static_cast<uint32_t>(in.srgb));
        hash = surfaceHash(in.rgba, hash);
    } else {
        for (const auto& color : in.color)
            for (float value : color) hashWord(hash, std::bit_cast<uint32_t>(value));
    }
    if (in.followCoast) {
        hashWord(hash, in.shoreWidth); hashWord(hash, in.shoreHeight);
        hashWord(hash, std::bit_cast<uint32_t>(in.waterElevation));
        for (float value : in.shoreBounds) hashWord(hash, std::bit_cast<uint32_t>(value));
        for (float value : in.shore) hashWord(hash, std::bit_cast<uint32_t>(value));
    }
    return hash == 0 ? 1 : hash;
}

namespace {
SurfaceColor followCoast(const SurfaceCookInput& in, SurfaceColor base, float u, float v) {
    if (!in.followCoast) return base;
    const float wx = in.topLeftX + u * in.worldSpan, wy = in.topLeftY - v * in.worldSpan;
    const float hnX = (wx - in.shoreBounds[0]) / std::max(in.shoreBounds[2], 1e-5f);
    const float hnY = (in.shoreBounds[1] - wy) / std::max(in.shoreBounds[3], 1e-5f);
    if (hnX < 0 || hnX > 1 || hnY < 0 || hnY > 1) return base;
    const float thick = in.waterElevation - shoreAt(in, hnX, hnY);
    if (std::abs(thick) > 24.0f) return base;
    const bool water = thick > 0;
    const float paint = waterPaint(base), want = water ? 1.0f - paint : paint;
    if (want < 0.02f) return base;
    const float ex = 1.0f / static_cast<float>(in.shoreWidth - 1), ey = 1.0f / static_cast<float>(in.shoreHeight - 1);
    float gx = shoreAt(in, hnX + ex, hnY) - shoreAt(in, hnX - ex, hnY);
    float gy = shoreAt(in, hnX, hnY - ey) - shoreAt(in, hnX, hnY + ey);
    const float len2 = gx * gx + gy * gy;
    if (len2 < 1e-10f) return base;
    const float scale = (water ? -1.0f : 1.0f) / std::sqrt(len2);
    gx *= scale; gy *= scale;
    auto found = base;
    for (int k = 1; k <= 4; ++k) {
        const auto c = colorAt(in, (wx + gx * (40.0f * static_cast<float>(k)) - in.topLeftX) / in.worldSpan,
                                   (in.topLeftY - (wy + gy * (40.0f * static_cast<float>(k)))) / in.worldSpan);
        const float p = waterPaint(c);
        if (water ? p > 0.5f : p < 0.5f) { found = c; break; }
    }
    return mixColor(base, found, want);
}
} // namespace

SurfaceColor evaluateSurfaceMacro(const SurfaceCookInput& in, float u, float v) {
    auto color = followCoast(in, filteredColor(in, axisSamples(u,in.colorWidth,0,in.sharp),axisSamples(v,in.colorHeight,1,in.sharp)),u,v);
    if (in.staticBreakup) color[3] = evaluateSurfaceBreakup(in.topLeftX + u * in.worldSpan, in.topLeftY - v * in.worldSpan);
    return color;
}

namespace {
// Ashima simplex response from noise.hglsl. The encoded blend fits the existing alpha channel.
float simplex(float vx, float vy) {
    constexpr float c0 = 0.211324865405187f, c1 = 0.366025403784439f;
    constexpr float c2 = -0.577350269189626f, c3 = 0.024390243902439f;
    const float skew = (vx + vy) * c1;
    float ix = std::floor(vx + skew), iy = std::floor(vy + skew);
    const float unskew = (ix + iy) * c0;
    const float x = vx - ix + unskew, y = vy - iy + unskew;
    const float i1x = x > y ? 1.0f : 0.0f, i1y = x > y ? 0.0f : 1.0f;
    auto mod289 = [](float a) { return a - std::floor(a * (1.0f / 289.0f)) * 289.0f; };
    auto permute = [&](float a) { return mod289(((a * 34.0f) + 1.0f) * a); };
    ix = mod289(ix); iy = mod289(iy);
    const float xs[3] = {x, x + c0 - i1x, x + c2};
    const float ys[3] = {y, y + c0 - i1y, y + c2};
    const float oxs[3] = {0, i1x, 1}, oys[3] = {0, i1y, 1};
    float value = 0;
    for (int k = 0; k < 3; ++k) {
        const float p = permute(permute(iy + oys[k]) + ix + oxs[k]);
        float m = std::max(0.5f - (xs[k] * xs[k] + ys[k] * ys[k]), 0.0f);
        m *= m; m *= m;
        const float a = 2.0f * (p * c3 - std::floor(p * c3)) - 1.0f;
        const float h = std::abs(a) - 0.5f;
        const float a0 = a - std::floor(a + 0.5f);
        m *= 1.79284291400159f - 0.85373472095314f * (a0 * a0 + h * h);
        value += m * (a0 * xs[k] + h * ys[k]);
    }
    return 130.0f * value;
}
float surfaceFbm(float x, float y, int octaves) {
    float value = 0, amplitude = 0.5f, frequency = 1;
    for (int i = 0; i < octaves; ++i) {
        value += amplitude * simplex(x * frequency, y * frequency);
        frequency *= 2; amplitude *= 0.5f;
    }
    return value;
}
} // namespace

float evaluateSurfaceBreakup(float worldX, float worldY) {
    const float low = surfaceFbm(worldX * 0.0035f, worldY * 0.0035f, 3) * 0.5f + 0.5f;
    const float high = surfaceFbm(worldX * 0.018f, worldY * 0.018f, 2) * 0.5f + 0.5f;
    return mix(low, high, 0.55f);
}

// Horizon-based hemisphere occlusion of one height lattice, baked once per height version (never per frame, no history).
// Per cell, 8 azimuths march kSteps outward (cell units, 128 world units each); the occlusion of an azimuth is the horizon rise
// above the local surface tangent in that direction, so a plane and a uniform slope stay 1.0 and a bowl darkens its centre.
std::vector<float> cookTerrainShapeAo(std::span<const float> heights, uint32_t side, float cellWorld) {
    constexpr int kDirs = 8;
    constexpr int kSteps[] = {1, 2, 3, 4, 6, 8, 12, 16};
    constexpr float kRadius = 16.0f;
    const int n = static_cast<int>(side);
    const auto height = [&](int x, int y) {
        return heights[static_cast<size_t>(std::clamp(y, 0, n - 1)) * side + static_cast<size_t>(std::clamp(x, 0, n - 1))];
    };
    const uint32_t out = side + 2;
    std::vector<float> ao(static_cast<size_t>(out) * out, 1.0f);
    float dirX[kDirs], dirY[kDirs];
    for (int k = 0; k < kDirs; ++k) {
        const float a = static_cast<float>(k) * (6.2831853f / kDirs);
        dirX[k] = std::cos(a); dirY[k] = std::sin(a);
    }
    const auto rows = [&](int first, int last) {
        for (int y = first; y < last; ++y) for (int x = -1; x <= n; ++x) {
            const int cx = std::clamp(x, 0, n - 1), cy = std::clamp(y, 0, n - 1);
            const float h0 = height(cx, cy);
            float occlusion = 0.0f;
            for (int k = 0; k < kDirs; ++k) {
                // Tangent elevation from the central slope along the azimuth (bilinear between lattice cells).
                const auto at = [&](float d) {
                    const float fx = static_cast<float>(cx) + dirX[k] * d, fy = static_cast<float>(cy) + dirY[k] * d;
                    const int ix = static_cast<int>(std::floor(fx)), iy = static_cast<int>(std::floor(fy));
                    const float tx = fx - static_cast<float>(ix), ty = fy - static_cast<float>(iy);
                    return (height(ix, iy) * (1 - tx) + height(ix + 1, iy) * tx) * (1 - ty) +
                           (height(ix, iy + 1) * (1 - tx) + height(ix + 1, iy + 1) * tx) * ty;
                };
                const float tangent = (at(1.0f) - at(-1.0f)) / (2.0f * cellWorld);
                float over = 0.0f;
                const float tangentAngle = std::atan(tangent);
                for (int step : kSteps) {
                    const float d = static_cast<float>(step);
                    const float rise = (at(d) - h0) / (d * cellWorld);
                    const float fall = 1.0f - (d / kRadius) * (d / kRadius) * 0.5f;   // far occluders count for less
                    over = std::max(over, (std::atan(rise) - tangentAngle) * fall);
                }
                occlusion += std::sin(std::clamp(over, 0.0f, 1.5707963f));
            }
            ao[static_cast<size_t>(y + 1) * out + static_cast<size_t>(x + 1)] = 1.0f - occlusion / static_cast<float>(kDirs);
        }
    };
    const unsigned workers = std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 4u);
    if (side >= 256 && workers > 1) {
        std::vector<std::jthread> pool;
        const int band = (n + 2 + static_cast<int>(workers) - 1) / static_cast<int>(workers);
        for (unsigned w = 1; w < workers; ++w)
            pool.emplace_back(rows, -1 + static_cast<int>(w) * band, std::min(-1 + static_cast<int>(w + 1) * band, n + 1));
        rows(-1, std::min(-1 + band, n + 1));
    } else rows(-1, n + 1);
    return ao;
}

std::optional<SurfaceGradients> cookSurfaceGradients(std::span<const float> heights, uint32_t side, bool bakeAo) {
    if (side < 2 || side > 4097 || heights.size() != static_cast<uint64_t>(side) * side) return {};
    for (float h : heights) if (!std::isfinite(h)) return {};
    SurfaceGradients result;
    result.side = side + 2;
    result.texels.resize(static_cast<size_t>(result.side) * result.side);
    const auto height = [&](int x, int y) {
        return heights[static_cast<size_t>(std::clamp(y, 0, static_cast<int>(side) - 1)) * side + static_cast<size_t>(std::clamp(x, 0, static_cast<int>(side) - 1))];
    };
    for (int y = -1; y <= static_cast<int>(side); ++y) for (int x = -1; x <= static_cast<int>(side); ++x)
        result.texels[static_cast<size_t>(y + 1) * result.side + static_cast<size_t>(x + 1)] = {
            -(height(x + 1, y) - height(x - 1, y)) / 256.0f,
             (height(x, y + 1) - height(x, y - 1)) / 256.0f};
    if (bakeAo) result.ao = cookTerrainShapeAo(heights, side, 128.0f);
    return result;
}

#if defined(_M_X64) || defined(__SSE2__)
namespace {
// Four texels of a row per vector. Every lane runs the scalar simplex()/evaluateSurfaceBreakup() operations in the
// same order with no fused multiply-add, so the bytes stay equal. floor() is truncate-and-correct (SSE2 has no
// roundps); it matches std::floor for |x| < 2^31, which cookSurface checks for the world span before using it.
inline __m128 floorV(__m128 x) {
    const __m128 t = _mm_cvtepi32_ps(_mm_cvttps_epi32(x));
    return _mm_sub_ps(t, _mm_and_ps(_mm_cmpgt_ps(t, x), _mm_set1_ps(1.0f)));
}
inline __m128 mod289V(__m128 a) {
    return _mm_sub_ps(a, _mm_mul_ps(floorV(_mm_mul_ps(a, _mm_set1_ps(1.0f / 289.0f))), _mm_set1_ps(289.0f)));
}
inline __m128 permuteV(__m128 a) {
    return mod289V(_mm_mul_ps(_mm_add_ps(_mm_mul_ps(a, _mm_set1_ps(34.0f)), _mm_set1_ps(1.0f)), a));
}
__m128 simplexV(__m128 vx, __m128 vy) {
    const __m128 c0 = _mm_set1_ps(0.211324865405187f), c1 = _mm_set1_ps(0.366025403784439f);
    const __m128 c2 = _mm_set1_ps(-0.577350269189626f), c3 = _mm_set1_ps(0.024390243902439f);
    const __m128 one = _mm_set1_ps(1.0f), half = _mm_set1_ps(0.5f);
    const __m128 skew = _mm_mul_ps(_mm_add_ps(vx, vy), c1);
    __m128 ix = floorV(_mm_add_ps(vx, skew)), iy = floorV(_mm_add_ps(vy, skew));
    const __m128 unskew = _mm_mul_ps(_mm_add_ps(ix, iy), c0);
    const __m128 x = _mm_add_ps(_mm_sub_ps(vx, ix), unskew), y = _mm_add_ps(_mm_sub_ps(vy, iy), unskew);
    const __m128 gt = _mm_cmpgt_ps(x, y);
    const __m128 i1x = _mm_and_ps(gt, one), i1y = _mm_andnot_ps(gt, one);
    ix = mod289V(ix); iy = mod289V(iy);
    const __m128 xs[3] = {x, _mm_sub_ps(_mm_add_ps(x, c0), i1x), _mm_add_ps(x, c2)};
    const __m128 ys[3] = {y, _mm_sub_ps(_mm_add_ps(y, c0), i1y), _mm_add_ps(y, c2)};
    const __m128 oxs[3] = {_mm_setzero_ps(), i1x, one}, oys[3] = {_mm_setzero_ps(), i1y, one};
    const __m128 signMask = _mm_set1_ps(-0.0f);
    __m128 value = _mm_setzero_ps();
    for (int k = 0; k < 3; ++k) {
        const __m128 p = permuteV(_mm_add_ps(_mm_add_ps(permuteV(_mm_add_ps(iy, oys[k])), ix), oxs[k]));
        __m128 m = _mm_max_ps(_mm_sub_ps(half, _mm_add_ps(_mm_mul_ps(xs[k], xs[k]), _mm_mul_ps(ys[k], ys[k]))), _mm_setzero_ps());
        m = _mm_mul_ps(m, m); m = _mm_mul_ps(m, m);
        const __m128 pc = _mm_mul_ps(p, c3);
        const __m128 a = _mm_sub_ps(_mm_mul_ps(_mm_set1_ps(2.0f), _mm_sub_ps(pc, floorV(pc))), one);
        const __m128 h = _mm_sub_ps(_mm_andnot_ps(signMask, a), half);
        const __m128 a0 = _mm_sub_ps(a, floorV(_mm_add_ps(a, half)));
        m = _mm_mul_ps(m, _mm_sub_ps(_mm_set1_ps(1.79284291400159f),
            _mm_mul_ps(_mm_set1_ps(0.85373472095314f), _mm_add_ps(_mm_mul_ps(a0, a0), _mm_mul_ps(h, h)))));
        value = _mm_add_ps(value, _mm_mul_ps(m, _mm_add_ps(_mm_mul_ps(a0, xs[k]), _mm_mul_ps(h, ys[k]))));
    }
    return _mm_mul_ps(_mm_set1_ps(130.0f), value);
}
__m128 fbmV(__m128 x, __m128 y, int octaves) {
    __m128 value = _mm_setzero_ps();
    float amplitude = 0.5f, frequency = 1;
    for (int i = 0; i < octaves; ++i) {
        value = _mm_add_ps(value, _mm_mul_ps(_mm_set1_ps(amplitude),
            simplexV(_mm_mul_ps(x, _mm_set1_ps(frequency)), _mm_mul_ps(y, _mm_set1_ps(frequency)))));
        frequency *= 2; amplitude *= 0.5f;
    }
    return value;
}
__m128 breakupV(__m128 wx, __m128 wy) {
    const __m128 half = _mm_set1_ps(0.5f);
    const __m128 low = _mm_add_ps(_mm_mul_ps(fbmV(_mm_mul_ps(wx, _mm_set1_ps(0.0035f)), _mm_mul_ps(wy, _mm_set1_ps(0.0035f)), 3), half), half);
    const __m128 high = _mm_add_ps(_mm_mul_ps(fbmV(_mm_mul_ps(wx, _mm_set1_ps(0.018f)), _mm_mul_ps(wy, _mm_set1_ps(0.018f)), 2), half), half);
    return _mm_add_ps(_mm_mul_ps(low, _mm_set1_ps(1.0f - 0.55f)), _mm_mul_ps(high, _mm_set1_ps(0.55f)));
}

// The same nine-tap filter as filteredColor, over float pixels: pixel (row r, column c) is at
// pix[((r - firstRow) * colorWidth + c) * 4].
SurfaceColor filteredColorRows(const float* pix, uint32_t firstRow, uint32_t colorWidth, const AxisSamples& xs, const AxisSamples& ys) {
    const auto at = [&](size_t pixel) { return _mm_loadu_ps(pix + pixel * 4); };
    const auto blend = [](__m128 a, __m128 b, float t) {
        return _mm_add_ps(_mm_mul_ps(a, _mm_set1_ps(1.0f - t)), _mm_mul_ps(b, _mm_set1_ps(t)));
    };
    auto sum = _mm_setzero_ps();
    for (size_t k = 0; k < xs.size(); ++k) {
        const auto& x = xs[k]; const auto& y = ys[k];
        const size_t a = static_cast<size_t>(y.lo - firstRow) * colorWidth, b = static_cast<size_t>(y.hi - firstRow) * colorWidth;
        const auto c = blend(blend(at(a + x.lo), at(a + x.hi), x.t), blend(at(b + x.lo), at(b + x.hi), x.t), y.t);
        sum = _mm_add_ps(sum, c);
    }
    SurfaceColor result;
    _mm_storeu_ps(result.data(), _mm_div_ps(sum, _mm_set1_ps(9.0f)));
    result[3] = 1;
    return result;
}

// True when followCoast returns its base colour for every texel whose uv lies in [u0,u1] x [v0,v1]: outside the shore
// field, or |thick| > 24 over the whole footprint. Catmull-Rom weights sum to 1 and their absolute sum is at most
// 1.25 per axis, so a 2D sample stays within 0.3 * range of the control points' range; one more unit of margin.
bool coastBlockClear(const SurfaceCookInput& in, float u0, float u1, float v0, float v1) {
    if (!in.followCoast) return true;
    const float wxa = in.topLeftX + u0 * in.worldSpan, wxb = in.topLeftX + u1 * in.worldSpan;
    const float wya = in.topLeftY - v0 * in.worldSpan, wyb = in.topLeftY - v1 * in.worldSpan;
    const float bw = std::max(in.shoreBounds[2], 1e-5f), bh = std::max(in.shoreBounds[3], 1e-5f);
    const float hx0 = (std::min(wxa, wxb) - in.shoreBounds[0]) / bw - 1e-4f, hx1 = (std::max(wxa, wxb) - in.shoreBounds[0]) / bw + 1e-4f;
    const float hy0 = (in.shoreBounds[1] - std::max(wya, wyb)) / bh - 1e-4f, hy1 = (in.shoreBounds[1] - std::min(wya, wyb)) / bh + 1e-4f;
    if (hx1 < 0 || hx0 > 1 || hy1 < 0 || hy0 > 1) return true;
    const auto cell = [](float h, uint32_t extent, int pad) {
        return std::clamp(static_cast<int>(std::floor(std::clamp(h, 0.0f, 1.0f) * static_cast<float>(extent - 1))) + pad, 0, static_cast<int>(extent) - 1);
    };
    const int cx0 = cell(hx0, in.shoreWidth, -2), cx1 = cell(hx1, in.shoreWidth, 3);
    const int cy0 = cell(hy0, in.shoreHeight, -2), cy1 = cell(hy1, in.shoreHeight, 3);
    float mn = std::numeric_limits<float>::max(), mx = std::numeric_limits<float>::lowest();
    for (int y = cy0; y <= cy1; ++y) for (int x = cx0; x <= cx1; ++x) {
        const float h = in.shore[static_cast<size_t>(y) * in.shoreWidth + x];
        mn = std::min(mn, h); mx = std::max(mx, h);
    }
    const float over = 0.3f * (mx - mn) + 1.0f;
    return in.waterElevation - (mx + over) > 24.0f || in.waterElevation - (mn - over) < -24.0f;
}
} // namespace
#endif

std::optional<SurfaceAsset> cookSurface(const SurfaceCookInput& in, const SurfaceCookControl& control) {
    const uint64_t source = surfaceCookSourceHash(in);
    if (source == 0) return {};
    const auto cancelled = [&] { return control.cancel && control.cancel->load(std::memory_order_relaxed); };
    if (cancelled()) return {};
    SurfaceAsset candidate;
    candidate.width = in.outputWidth; candidate.height = in.outputHeight; candidate.sourceHash = source;
    candidate.macroColor.resize(static_cast<size_t>(candidate.width) * candidate.height);
    std::vector<AxisSamples> xs(candidate.width), ys(candidate.height);
    for (uint32_t x=0; x<candidate.width; ++x)
        xs[x]=axisSamples((static_cast<float>(x)+0.5f)/static_cast<float>(candidate.width),in.colorWidth,0,in.sharp);
    for (uint32_t y=0; y<candidate.height; ++y)
        ys[y]=axisSamples((static_cast<float>(y)+0.5f)/static_cast<float>(candidate.height),in.colorHeight,1,in.sharp);
    const auto rowsScalar = [&](uint32_t first, uint32_t end) {
        for (uint32_t y=first; y<end; ++y)
            for (uint32_t x=0; x<candidate.width; ++x) {
                candidate.macroColor[static_cast<size_t>(y)*candidate.width+x]=followCoast(in,filteredColor(in,xs[x],ys[y]),
                    (static_cast<float>(x)+0.5f)/static_cast<float>(candidate.width),(static_cast<float>(y)+0.5f)/static_cast<float>(candidate.height));
                if (in.staticBreakup) candidate.macroColor[static_cast<size_t>(y)*candidate.width+x][3] = evaluateSurfaceBreakup(
                    in.topLeftX + (static_cast<float>(x)+0.5f)/static_cast<float>(candidate.width)*in.worldSpan,
                    in.topLeftY - (static_cast<float>(y)+0.5f)/static_cast<float>(candidate.height)*in.worldSpan);
            }
    };
#if defined(_M_X64) || defined(__SSE2__)
    // Bands of rows: the source rows a band reads are converted once to float pixels (sRGB table lookups no longer
    // run 36 times per texel), the breakup runs four texels per vector, and blocks away from the shore skip followCoast.
    constexpr size_t kRowBufferLimit = 96u << 20;   // bytes of converted source rows one worker may hold; larger bands go scalar
    const bool breakupVector = !in.staticBreakup || (std::abs(in.topLeftX) + in.worldSpan < 1.0e7f && std::abs(in.topLeftY) + in.worldSpan < 1.0e7f);
    const auto rows = [&](uint32_t first, uint32_t end) {
        uint32_t rmin = 0, rmax = 0;
        const float* pix = nullptr;
        std::unique_ptr<float[]> converted;
        if (!breakupVector) return rowsScalar(first, end);
        if (in.rgba.empty()) pix = in.color.data()->data();
        else {
            rmin = in.colorHeight; rmax = 0;
            for (uint32_t y = first; y < end; ++y) for (const auto& s : ys[y]) { rmin = std::min(rmin, s.lo); rmax = std::max(rmax, s.hi); }
            const size_t count = static_cast<size_t>(rmax - rmin + 1) * in.colorWidth;
            if (count * 16 > kRowBufferLimit) return rowsScalar(first, end);
            converted.reset(new float[count * 4]);
            const auto& table = srgbTable();
            const uint8_t* src = in.rgba.data() + static_cast<size_t>(rmin) * in.colorWidth * 4;
            float* dst = converted.get();
            for (size_t i = 0; i < count; ++i, src += 4, dst += 4) {
                if (in.srgb) { dst[0] = table[src[0]]; dst[1] = table[src[1]]; dst[2] = table[src[2]]; }
                else { dst[0] = static_cast<float>(src[0]) / 255.0f; dst[1] = static_cast<float>(src[1]) / 255.0f; dst[2] = static_cast<float>(src[2]) / 255.0f; }
                dst[3] = 1;
            }
            pix = converted.get();
        }
        const float fw = static_cast<float>(candidate.width), fh = static_cast<float>(candidate.height);
        constexpr uint32_t kBlock = 64;
        for (uint32_t x0 = 0; x0 < candidate.width; x0 += kBlock) {
            const uint32_t x1 = std::min(candidate.width, x0 + kBlock);
            const bool clear = coastBlockClear(in, (static_cast<float>(x0)+0.5f)/fw, (static_cast<float>(x1-1)+0.5f)/fw,
                                               (static_cast<float>(first)+0.5f)/fh, (static_cast<float>(end-1)+0.5f)/fh);
            for (uint32_t y = first; y < end; ++y) {
                auto* out = &candidate.macroColor[static_cast<size_t>(y)*candidate.width];
                const float v = (static_cast<float>(y)+0.5f)/fh;
                for (uint32_t x = x0; x < x1; ++x) {
                    out[x] = filteredColorRows(pix, rmin, in.colorWidth, xs[x], ys[y]);
                    if (!clear) out[x] = followCoast(in, out[x], (static_cast<float>(x)+0.5f)/fw, v);
                }
                if (!in.staticBreakup) continue;
                const __m128 wy = _mm_set1_ps(in.topLeftY - v*in.worldSpan);
                uint32_t x = x0;
                for (; x + 4 <= x1; x += 4) {
                    const __m128 xf = _mm_add_ps(_mm_set1_ps(static_cast<float>(x)), _mm_setr_ps(0.0f, 1.0f, 2.0f, 3.0f));
                    const __m128 wx = _mm_add_ps(_mm_set1_ps(in.topLeftX),
                        _mm_mul_ps(_mm_div_ps(_mm_add_ps(xf, _mm_set1_ps(0.5f)), _mm_set1_ps(fw)), _mm_set1_ps(in.worldSpan)));
                    float b[4];
                    _mm_storeu_ps(b, breakupV(wx, wy));
                    for (uint32_t n = 0; n < 4; ++n) out[x + n][3] = b[n];
                }
                for (; x < x1; ++x) out[x][3] = evaluateSurfaceBreakup(
                    in.topLeftX + (static_cast<float>(x)+0.5f)/fw*in.worldSpan, in.topLeftY - v*in.worldSpan);
            }
        }
    };
#else
    const auto& rows = rowsScalar;
#endif
    if (candidate.macroColor.size() >= 1024u*1024u && candidate.height > 1) {
        // Every texel is a pure function of its own inputs and rows have disjoint outputs, so any worker count and
        // any row order give the same bytes. Workers (the caller is one) take 8-row bands from a shared counter;
        // the load waits on this cook, so it may use all but one hardware thread.
        const unsigned lanes = std::clamp(std::thread::hardware_concurrency(), 2u, 16u) - 1u;
        std::atomic<uint32_t> nextBand{0};
        constexpr uint32_t kBand = 8;
        const auto drain = [&] {
            for (uint32_t b; !cancelled() && (b = nextBand.fetch_add(1, std::memory_order_relaxed)) * kBand < candidate.height;)
                rows(b * kBand, std::min(candidate.height, (b + 1) * kBand));
        };
        {
            std::vector<std::jthread> pool;
            for (unsigned w = 1; w < lanes; ++w) pool.emplace_back([&] { if (control.belowNormal) setCurrentThreadBelowNormal(); drain(); });
            drain();
        }
    } else rows(0,candidate.height);
    if (cancelled() || !validSurfaceAsset(candidate, source)) return {};
    return candidate;
}

std::optional<SurfaceAsset> resolveSurfaceAsset(const SurfaceCookInput& input, std::span<const uint8_t> candidate,
                                                const std::string& cacheDir, const char** origin) {
    const auto source = surfaceCookSourceHash(input);
    if (source == 0) return {};
    if (origin) *origin = "precooked";
    if (auto cached = decodeSurfaceAsset(candidate, source)) return cached;
    if (origin) *origin = "cache";
    if (auto cached = loadCachedSurfaceAsset(cacheDir, source)) return cached;
    auto cooked = cookSurface(input);
    if (origin) *origin = "cooked";
    if (cooked && !cacheDir.empty() && storeCachedSurfaceAsset(cacheDir, *cooked) && origin) *origin = "cooked+stored";
    return cooked;
}

namespace {
float snowStep(float lo, float hi, float v) {
    const float t = std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// fn(y0, y1) over disjoint row bands, the caller among the workers; the result does not depend on the count.
template <class F> void snowRows(int h, const F& fn) {
    const int lanes = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, 1, 15), band = (h + lanes - 1) / lanes;
    std::vector<std::jthread> pool;
    for (int y = band; y < h; y += band) pool.emplace_back([&fn, y, band, h] { fn(y, std::min(y + band, h)); });
    fn(0, std::min(band, h));
}
// Mean over a square of radius r texels, clipped at the edges.
std::vector<float> snowBox(const std::vector<float>& m, int w, int h, int r) {
    std::vector<double> sum(static_cast<size_t>(w + 1) * (h + 1), 0.0);
    snowRows(h, [&](int from, int to) {   // row sums first, then down the columns: the same additions as one pass
        for (int y = from; y < to; ++y) {
            double row = 0;
            for (int x = 0; x < w; ++x) sum[static_cast<size_t>(y + 1) * (w + 1) + x + 1] = row += m[static_cast<size_t>(y) * w + x];
        }
    });
    snowRows(w, [&](int from, int to) {
        for (int y = 1; y < h; ++y) for (int x = from + 1; x <= to; ++x)
            sum[static_cast<size_t>(y + 1) * (w + 1) + x] += sum[static_cast<size_t>(y) * (w + 1) + x];
    });
    std::vector<float> out(m.size());
    snowRows(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) for (int x = 0; x < w; ++x) {
            const int x0 = std::max(x - r, 0), x1 = std::min(x + r + 1, w), y0 = std::max(y - r, 0), y1 = std::min(y + r + 1, h);
            out[static_cast<size_t>(y) * w + x] = static_cast<float>((sum[static_cast<size_t>(y1) * (w + 1) + x1] - sum[static_cast<size_t>(y0) * (w + 1) + x1] -
                sum[static_cast<size_t>(y1) * (w + 1) + x0] + sum[static_cast<size_t>(y0) * (w + 1) + x0]) / static_cast<double>((x1 - x0) * (y1 - y0)));
        }
    });
    return out;
}
float snowLattice(int x, int y, uint32_t seed) {
    uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^ seed * 83492791u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>(h >> 24) / 255.0f - 0.5f;
}
float snowNoiseAt(float x, float y, uint32_t seed) {
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    return std::lerp(std::lerp(snowLattice(ix, iy, seed), snowLattice(ix + 1, iy, seed), fx),
                     std::lerp(snowLattice(ix, iy + 1, seed), snowLattice(ix + 1, iy + 1, seed), fx), fy);
}
// The cover (0..1) of a snow map. painted = the colour map's snow share per texel (row 0 north).
// Score: faces away from the sun, hollow, lee of the one wind, high, and a little of the paint and of noise; then per region
// (about 150 m) the threshold that leaves the region's painted share above it.
std::vector<float> snowLayout(const std::vector<float>& painted, int w, int h, const mc2terrain::SnowShape& shape) {
    const size_t count = static_cast<size_t>(w) * h;
    const float tw = shape.span / static_cast<float>(w);
    const int side = static_cast<int>(shape.heightSide);
    const auto texels = [&](float wu) { return std::max(1, static_cast<int>(wu / tw + 0.5f)); };
    std::vector<float> z(count);
    snowRows(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) for (int x = 0; x < w; ++x) {
            const float vx = (x + 0.5f) * side / w, vy = (y + 0.5f) * side / h;
            const int ix = std::clamp(static_cast<int>(vx), 0, side - 2), iy = std::clamp(static_cast<int>(vy), 0, side - 2);
            const float fx = std::clamp(vx - ix, 0.0f, 1.0f), fy = std::clamp(vy - iy, 0.0f, 1.0f);
            const auto at = [&](int cx, int row) { return shape.height[static_cast<size_t>(side - 1 - row) * side + cx]; };
            z[static_cast<size_t>(y) * w + x] = std::lerp(std::lerp(at(ix, iy), at(ix + 1, iy), fx), std::lerp(at(ix, iy + 1), at(ix + 1, iy + 1), fx), fy);
        }
    });
    z = snowBox(snowBox(z, w, h, texels(60.0f)), w, h, texels(60.0f));
    std::vector<float> low40, low120, paint;
    {
        const std::jthread t1([&] { low40 = snowBox(z, w, h, texels(200.0f)); }), t2([&] { low120 = snowBox(z, w, h, texels(600.0f)); });
        paint = snowBox(painted, w, h, texels(60.0f));
    }
    const auto wind = mc2terrain::snowWindTo(shape.sun[0], shape.sun[1]);
    std::vector<float> sunTerm(count), lee(count), steep(count), land(count);
    double mean = 0, sunSq = 0, leeSq = 0, sq40 = 0, sq120 = 0;
    snowRows(h, [&](int from, int to) {
    for (int y = from; y < to; ++y) for (int x = 0; x < w; ++x) {
        const size_t i = static_cast<size_t>(y) * w + x;
        const float gx = (z[static_cast<size_t>(y) * w + std::min(x + 1, w - 1)] - z[static_cast<size_t>(y) * w + std::max(x - 1, 0)]) / (2 * tw);
        const float gy = (z[static_cast<size_t>(std::max(y - 1, 0)) * w + x] - z[static_cast<size_t>(std::min(y + 1, h - 1)) * w + x]) / (2 * tw);
        const float inv = 1.0f / std::sqrt(gx * gx + gy * gy + 1.0f);
        sunTerm[i] = shape.sun[2] - (-gx * shape.sun[0] - gy * shape.sun[1] + shape.sun[2]) * inv;   // > 0: faces away
        lee[i] = -(gx * wind[0] + gy * wind[1]);
        steep[i] = std::acos(std::clamp(inv, -1.0f, 1.0f)) * 57.29578f;
        land[i] = z[i] < shape.waterLevel ? 0.0f : 1.0f;
    }
    });
    for (size_t i = 0; i < count; ++i) mean += z[i];
    mean /= static_cast<double>(count);
    double sunMean = 0, leeMean = 0;
    for (size_t i = 0; i < count; ++i) { sunMean += sunTerm[i]; leeMean += lee[i]; }
    sunMean /= count; leeMean /= count;
    for (size_t i = 0; i < count; ++i) {
        sunSq += (sunTerm[i] - sunMean) * (sunTerm[i] - sunMean); leeSq += (lee[i] - leeMean) * (lee[i] - leeMean);
        sq40 += static_cast<double>(low40[i] - z[i]) * (low40[i] - z[i]); sq120 += static_cast<double>(low120[i] - z[i]) * (low120[i] - z[i]);
    }
    const auto dev = [&](double sq, float floor) { return std::max(static_cast<float>(std::sqrt(sq / static_cast<double>(count))), floor); };
    const float sunDev = dev(sunSq, 0.04f), leeDev = dev(leeSq, 0.08f), dev40 = dev(sq40, 12.0f), dev120 = dev(sq120, 30.0f);
    std::vector<float> score(count);
    snowRows(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(y) * w + x;
            const float wx = x * tw, wy = y * tw;
            score[i] = 1.4f * sunTerm[i] / sunDev + 0.55f * (low40[i] - z[i]) / dev40 + 0.35f * (low120[i] - z[i]) / dev120 +
                       0.5f * lee[i] / leeDev + 0.15f * (z[i] - static_cast<float>(mean)) / 100.0f + 0.7f * (paint[i] - 0.5f) +
                       0.55f * snowNoiseAt(wx / 90.0f, wy / 90.0f, 1) + 0.6f * snowNoiseAt(wx / 40.0f, wy / 40.0f, 2);
        }
    });
    const int region = texels(350.0f);
    const auto reg = [&](const std::vector<float>& m) { return snowBox(snowBox(m, w, h, region), w, h, region / 2); };
    std::vector<float> a(count), b(count), c(count);
    for (size_t i = 0; i < count; ++i) { a[i] = painted[i] * land[i]; b[i] = score[i] * land[i]; c[i] = score[i] * score[i] * land[i]; }
    std::vector<float> weight, share, mu, second;
    {
        const std::jthread t1([&] { share = reg(a); }), t2([&] { mu = reg(b); }), t3([&] { second = reg(c); });
        weight = reg(land);
    }
    std::vector<float> cover(count);
    snowRows(h, [&](int from, int to) {
        for (size_t i = static_cast<size_t>(from) * w; i < static_cast<size_t>(to) * w; ++i) {
            const float n = std::max(weight[i], 1e-3f), s = share[i] / n, m = mu[i] / n;
            const float sd = std::sqrt(std::max(second[i] / n - m * m, 0.04f));
            // Normal quantile of 1 - s (Abramowitz and Stegun 26.2.23): the threshold that leaves the share s above it.
            const float p = std::clamp(1.0f - s, 1e-4f, 1.0f - 1e-4f), t = std::sqrt(-2.0f * std::log(std::min(p, 1.0f - p)));
            float q = t - (2.515517f + 0.802853f * t + 0.010328f * t * t) / (1.0f + 1.432788f * t + 0.189269f * t * t + 0.001308f * t * t * t);
            if (p < 0.5f) q = -q;
            float v = snowStep(-0.7f, 0.7f, (score[i] - m) / sd - q);   // a wide edge: thin, broken snow (the shader sharpens it)
            v = std::max(v * snowStep(0.02f, 0.10f, s), snowStep(0.88f, 0.98f, s));
            cover[i] = v * (1.0f - snowStep(35.0f, 45.0f, steep[i])) * land[i];
        }
    });
    // Lone specks far from any snow go.
    const std::vector<float> around = snowBox(cover, w, h, texels(200.0f));
    for (size_t i = 0; i < count; ++i) cover[i] *= snowStep(0.03f, 0.09f, around[i]);
    return snowBox(cover, w, h, 1);
}
} // namespace

// Why snow has melted off a slab: the warm sunny side of walls and the ground round dark things. Why it has stayed: the
// shade behind buildings. Both from the objects' outlines and the map's sun, on the material map's texels (about 3 m).
namespace {
void snowReasons(std::vector<float>& melt, std::vector<float>& shade, int w, int h, float span, float left, float top,
                 float sunX, float sunY, float sunZ, std::span<const SlabObject> objects) {
    const float flat = std::max(std::sqrt(sunX * sunX + sunY * sunY), 1e-3f), dx = sunX / flat, dy = sunY / flat;
    const float run = std::clamp(flat / std::max(sunZ, 0.05f), 0.2f, 3.0f);   // shadow length per unit of height
    const float tw = span / w, th = span / h;
    // Row bands side by side: a band looks at every object and keeps to its own rows.
    snowRows(h, [&](int from, int to) { for (const SlabObject& o : objects) {
        float x0 = o.p[0][0], x1 = x0, y0 = o.p[0][1], y1 = y0;
        for (int k = 1; k < 4; ++k) {
            x0 = std::min(x0, o.p[k][0]); x1 = std::max(x1, o.p[k][0]);
            y0 = std::min(y0, o.p[k][1]); y1 = std::max(y1, o.p[k][1]);
        }
        const float wide = std::max(x1 - x0, y1 - y0);
        const bool small = wide > 18.0f && wide < 110.0f && o.height < 60.0f;   // posts and pegs melt nothing
        const float heat = std::min(35.0f + 0.3f * o.height, 90.0f), length = std::min(o.height * run, 500.0f);
        const float reach = std::max(heat, length);
        const int ax = std::clamp(static_cast<int>((x0 - reach - left) / tw), 0, w), bx = std::clamp(static_cast<int>((x1 + reach - left) / tw) + 1, 0, w);
        const int ay = std::clamp(static_cast<int>((top - y1 - reach) / th), from, to), by = std::clamp(static_cast<int>((top - y0 + reach) / th) + 1, from, to);
        const auto inside = [&](float px, float py) {
            int turns = 0;
            for (int k = 0; k < 4; ++k) {
                const float ex = o.p[(k + 1) & 3][0] - o.p[k][0], ey = o.p[(k + 1) & 3][1] - o.p[k][1];
                turns += ex * (py - o.p[k][1]) - ey * (px - o.p[k][0]) > 0 ? 1 : -1;
            }
            return turns == 4 || turns == -4;
        };
        for (int y = ay; y < by; ++y) for (int x = ax; x < bx; ++x) {
            const float px = left + (x + 0.5f) * tw, py = top - (y + 0.5f) * th;
            const size_t i = static_cast<size_t>(y) * w + x;
            float best = 1e30f, nx = 0, ny = 0;
            for (int k = 0; k < 4; ++k) {
                const float ex = o.p[(k + 1) & 3][0] - o.p[k][0], ey = o.p[(k + 1) & 3][1] - o.p[k][1];
                const float t = std::clamp(((px - o.p[k][0]) * ex + (py - o.p[k][1]) * ey) / std::max(ex * ex + ey * ey, 1e-3f), 0.0f, 1.0f);
                const float qx = px - o.p[k][0] - t * ex, qy = py - o.p[k][1] - t * ey, d = qx * qx + qy * qy;
                if (d < best) { best = d; nx = qx; ny = qy; }
            }
            const float d = std::sqrt(best), facing = (nx * dx + ny * dy) / std::max(d, 1e-3f);
            const bool under = inside(px, py);
            if (!under) {
                if (d < heat) melt[i] = std::max(melt[i], (1.0f - snowStep(0.35f * heat, heat, d)) * snowStep(-0.1f, 0.5f, facing) *
                                                             snowStep(12.0f, 40.0f, o.height));
                if (small && d < 30.0f) melt[i] = std::max(melt[i], 0.75f * (1.0f - snowStep(8.0f, 30.0f, d)));
                for (float t = 6.0f; t < length; t += 12.0f)
                    if (inside(px + dx * t, py + dy * t)) { shade[i] = std::max(shade[i], 1.0f - snowStep(0.7f * length, length, t)); break; }
            }
        }
    } });
}
}  // namespace

// Snow under paving and roads: B of a hard texel holds how much of the slab there still lies under snow. It takes the snow
// share of the open ground around it (about 160 wu, or about 500 wu in the middle of a large town), thins out toward bare
// ground, and loses what has melted (snowReasons). Rebuilt from the immutable base weights and the current hard coverage
// (A), so a coverage change needs no other state.
void spreadPavingSnow(std::span<const uint8_t> base, std::span<uint8_t> rgba, int w, int h, float span, float left, float top,
                      float sunX, float sunY, float sunZ, std::span<const SlabObject> objects) {
    if (span <= 0 || base.size() < static_cast<size_t>(w) * h * 4 || rgba.size() < base.size()) return;
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<float> open(n), snow(n), melt(n), shade(n);
    for (size_t i = 0; i < n; ++i) {
        open[i] = 1.0f - rgba[4*i+3] / 255.0f;
        snow[i] = open[i] * base[4*i+2] / 255.0f;
    }
    snowReasons(melt, shade, w, h, span, left, top, sunX, sunY, sunZ, objects);
    const int r = std::max(1, static_cast<int>(160.0f * w / span + 0.5f));
    const auto blur = [&](const std::vector<float>& field, int radius) {
        return snowBox(snowBox(field, w, h, radius), w, h, std::max(1, radius / 4));
    };
    std::vector<float> support, mass, wideSupport, wideMass, edgeSupport, edgeMass;
    {   // beside each other: this runs on the loading screen
        const std::jthread t1([&] { support = blur(open, r); }), t2([&] { mass = blur(snow, r); }),
            t3([&] { wideSupport = blur(open, 3 * r); }), t4([&] { wideMass = blur(snow, 3 * r); });
        // Beside bare ground the slab's snow thins out over the last few metres instead of ending in the slab's straight line.
        edgeSupport = snowBox(open, w, h, 2);
        edgeMass = snowBox(snow, w, h, 2);
    }
    snowRows(h, [&](int from, int to) { for (size_t i = static_cast<size_t>(from) * w; i < static_cast<size_t>(to) * w; ++i) {
        if (open[i] == 1.0f) continue;
        const float local = base[4*i+2] / 255.0f;
        const float wide = std::lerp(local, wideMass[i] / std::max(0.001f, wideSupport[i]), snowStep(0.001f, 0.04f, wideSupport[i]));
        const float share = std::lerp(wide, mass[i] / std::max(0.001f, support[i]), snowStep(0.02f, 0.2f, support[i]));
        const float beside = snowStep(0.05f, 0.6f, edgeMass[i] / std::max(0.001f, edgeSupport[i]));
        const float edge = snowStep(0.0f, 0.3f, edgeSupport[i]);
        // The open middle of a slab keeps its snow: that is the approved look. Bare places come from walls, wrecks, shade and edges.
        const float bare = std::clamp((0.02f + 0.85f * melt[i]) * (1.0f - 0.9f * shade[i]) * (1.0f - edge * beside), 0.0f, 1.0f);   // beside snow a melted place ends before the border
        const float pad = snowStep(0.05f, 0.85f, share) * std::lerp(1.0f, beside, edge) * (1.0f - bare);
        rgba[4*i+2] = static_cast<uint8_t>(std::lround(255 * std::clamp(std::lerp(pad, local, open[i]), 0.0f, 1.0f)));
    } });
}

std::vector<uint8_t> roadArtSides(std::span<const uint8_t> atlas, int atlasSide, int grid, int count) {
    if (grid <= 0 || atlasSide < grid * 16 || count <= 0 || count > grid * grid ||
        atlas.size() < static_cast<size_t>(atlasSide) * atlasSide * 4) return {};
    const int cell = atlasSide / grid, strip = std::max(cell / 16, 2);
    std::vector<uint8_t> sides(static_cast<size_t>(count));
    for (int k = 0; k < count; ++k) for (int d = 0; d < 4; ++d) {
        int middle = 0, ends = 0;
        for (int a = 0; a < cell; ++a) for (int b = 1; b <= strip; ++b) {   // one texel in: the very edge may be a seam
            const int u = d < 2 ? a : d == 2 ? b : cell - 1 - b, v = d < 2 ? (d == 0 ? b : cell - 1 - b) : a;
            const uint8_t* t = &atlas[(static_cast<size_t>((k / grid) * cell + v) * atlasSide + (k % grid) * cell + u) * 4];
            const bool dark = t[3] > 127 && 299 * t[0] + 587 * t[1] + 114 * t[2] < 100000;   // asphalt about 70, concrete about 150
            if (a >= cell * 2 / 5 && a < cell * 3 / 5) middle += dark;
            else if (a < cell / 5 || a >= cell * 4 / 5) ends += dark;
        }
        // a street crosses a side in its middle and leaves its ends alone; a dark rim line or a dark pad does not
        if (middle > 0.7f * (cell / 5) * strip && ends < 0.25f * (2 * cell / 5) * strip)
            sides[static_cast<size_t>(k)] |= static_cast<uint8_t>(1 << d);
    }
    return sides;
}

bool markAsphalt(std::span<uint32_t> words, int side, std::span<const RoadTile> tiles, std::span<const uint8_t> art) {
    const size_t width = static_cast<size_t>(side), plane = width * width;
    if (side < 2 || words.size() < 2 * plane || tiles.size() != plane) return false;
    auto roads = words.subspan(plane, plane);
    constexpr uint32_t valid = 0x80000000u, overlay = 1u << 24, street = 1u << 25;
    std::vector<uint8_t> sides(plane), field(plane);   // field: 1 + the painted street tiles in a row since the last runway or taxiway tile
    std::vector<size_t> open;
    for (size_t i = 0; i < plane; ++i) {
        if (tiles[i] == RoadTile::Runway) { field[i] = 1; open.push_back(i); }
        const bool solid = (words[i] & 0xc0000000u) == valid;
        // Only a whole paving cell can supply a painted street. A transition can borrow a corner's layer.
        const bool separate = (roads[i] & (valid | kRoadDecal)) != 0;
        if (separate) {
            if (tiles[i] != RoadTile::Paved || (solid && (roads[i] & 0x10000u))) continue;
        } else if (!solid || (tiles[i] != RoadTile::Empty && tiles[i] != RoadTile::Paved)) continue;
        const uint32_t layer = (separate ? roads[i] : words[i]) & 0xffffu;
        if (layer < art.size()) sides[i] = art[layer];
    }
    const auto neighbour = [width, plane](size_t i, int d) {
        if (d == 0) return i >= width ? i - width : plane;
        if (d == 1) return i + width < plane ? i + width : plane;
        if (d == 2) return i % width ? i - 1 : plane;
        return (i + 1) % width ? i + 1 : plane;
    };
    // Taxiways share the paved overlay type: they and their short painted links keep their look. A longer painted run is a street,
    // so an airport does not take the town behind it along.
    constexpr int kLink = 2;
    while (!open.empty()) {
        const size_t i = open.back();
        open.pop_back();
        for (int d = 0; d < 4; ++d) {
            const size_t j = neighbour(i, d);
            if (j >= plane || (tiles[j] != RoadTile::Paved && !sides[j])) continue;
            const bool own = (roads[j] & (valid | kRoadDecal)) != 0;   // a piece of its own; else painted into the paving, whatever its type says
            const int run = own ? 1 : field[i] + 1;
            if (run > 1 + kLink || (field[j] && field[j] <= run)) continue;
            field[j] = static_cast<uint8_t>(run);
            open.push_back(j);
        }
    }
    bool any = false;
    for (size_t i = 0; i < plane; ++i) {
        const bool decal = (roads[i] & kRoadDecal) != 0;
        if (decal) roads[i] &= ~0xffffu;
        if (field[i]) { roads[i] &= ~kRoadDecal; continue; }
        if (!decal && !sides[i]) continue;
        if (!decal && !(roads[i] & valid)) {
            bool joined = false;
            for (int d = 0; d < 4; ++d) {
                const size_t j = neighbour(i, d);
                if (j < plane && (sides[i] & (1 << d)) && (sides[j] & (1 << (d ^ 1)))) joined = true;
            }
            if (!joined) continue;
        }
        if (!decal) roads[i] |= (roads[i] & valid) ? overlay : street;
        roads[i] |= uint32_t{sides[i]} << 26;
        any = true;
    }
    return any;
}

std::vector<std::array<int, 3>> markRoadEnds(std::span<uint32_t> words, int side, std::span<const uint8_t> art,
                                             std::span<const SlabObject> objects) {
    std::vector<std::array<int, 3>> ends;
    const size_t plane = static_cast<size_t>(side) * side;
    if (side < 8 || art.empty() || words.size() < 2 * plane) return ends;
    // the sides of a tile its road art reaches: the road word's art, else the paving's
    const auto reaches = [&](int x, int y) {
        const size_t i = static_cast<size_t>(y) * side + x;
        const uint32_t word = (words[plane + i] & 0x80000000u) ? words[plane + i] : words[i];
        const uint32_t layer = word & 0xffffu;
        return (word & 0x80000000u) && layer < art.size() ? art[layer] : uint8_t{0};
    };
    const float half = side * 64.0f;   // 128 wu a tile
    static constexpr int kWay[4][2] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};   // north, south, west, east
    static constexpr int kBack[4] = {1, 0, 3, 2};
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const uint8_t here = reaches(x, y);
        if (!here) continue;
        // bits 17-20: the sides the street reaches; the shader lays the road's snow along its middle line
        words[plane + static_cast<size_t>(y) * side + x] |= static_cast<uint32_t>(here) << 17;
        if (x < 3 || y < 3 || x >= side - 3 || y >= side - 3) continue;   // a road into the map edge does not end
        for (int d = 0; d < 4; ++d) {
            const int dx = kWay[d][0], dy = kWay[d][1], back = kBack[d];
            // comes from behind, joined there, and nothing leaves to the sides
            if (!(here & (1 << back)) || !(reaches(x - dx, y - dy) & (1 << d))) continue;
            if (here & ~((1 << back) | (1 << d))) continue;
            if (reaches(x + dx, y + dy) & (1 << back)) continue;   // goes on
            // open ground ahead: no solid paving there (a transition cell is its rim)
            const uint32_t ahead = words[static_cast<size_t>(y + dy) * side + x + dx];
            if ((ahead & 0x80000000u) && !(ahead & 0x40000000u)) continue;
            const float cx = (x + dx + 0.5f) * 128.0f - half, cy = half - (y + dy + 0.5f) * 128.0f;
            bool blocked = false;
            for (const SlabObject& o : objects) {
                const float ox = 0.25f * (o.p[0][0] + o.p[1][0] + o.p[2][0] + o.p[3][0]), oy = 0.25f * (o.p[0][1] + o.p[1][1] + o.p[2][1] + o.p[3][1]);
                blocked = blocked || (std::abs(ox - cx) < 80.0f && std::abs(oy - cy) < 80.0f);
            }
            if (blocked) continue;
            // bit 21: the end crosses the tile; bit 22: the art stops at the tile's middle
            words[plane + static_cast<size_t>(y) * side + x] |= (here & (1 << d)) ? 1u << 21 : 1u << 22;
            ends.push_back({x, y, d});
        }
    }
    return ends;
}

std::vector<uint8_t> cookSurfaceMaterials(const SurfaceAsset& surface,
    std::span<const float> materials, uint32_t side, std::span<const uint8_t> control, uint32_t controlSide,
    uint32_t width, uint32_t height, bool sandProfile, float snowNearTexels, const SnowShape* snowShape) {
    if (!validSurfaceAsset(surface, surface.sourceHash) || !sizeOk(width, height) ||
        (!materials.empty() && (side < 2 || materials.size() != static_cast<uint64_t>(side) * side)) ||
        (!control.empty() && (controlSide < 1 || control.size() != static_cast<uint64_t>(controlSide) * controlSide * 4))) return {};
    const auto smooth = [](float lo, float hi, float v) {
        const float t = std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const auto colorAt = [&](uint32_t x, uint32_t y) -> const SurfaceColor& {
        const float u = (static_cast<float>(x) + 0.5f) / width, v = (static_cast<float>(y) + 0.5f) / height;
        return surface.macroColor[static_cast<size_t>(std::min(static_cast<uint32_t>(v * surface.height), surface.height - 1)) * surface.width +
                                  std::min(static_cast<uint32_t>(u * surface.width), surface.width - 1)];
    };
    // MC2_SNOW_LOOK (snowNearTexels > 0): snow read from the painted colour with the trees' numbers (canopy_snow.slang):
    // bright and neutral to blue, plus painted blue shade where bright snow lies within snowNearTexels.
    const auto brightSnow = [&](const SurfaceColor& c) {
        const float high = std::max({c[0], c[1], c[2], 0.004f}), low = std::min({c[0], c[1], c[2]});
        return smooth(0.38f, 0.52f, 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2] + 0.8f * (c[2] - c[0])) *
               (1.0f - smooth(0.16f, 0.28f, (high - low) / high)) * (1.0f - smooth(0.08f, 0.13f, (c[0] - c[2]) / high));
    };
    // Wider than the trees' shade: painted shade on snow reaches near black with hardly any blue left, and left unclassed it
    // reads as bare brown-grey ground inside the snow field. The bright-snow gate keeps maps without snow at nothing.
    const auto shadedSnow = [&](const SurfaceColor& c) {
        const float high = std::max({c[0], c[1], c[2], 0.004f});
        return smooth(-0.02f, 0.06f, (c[2] - c[0]) / high) * smooth(-0.04f, 0.03f, (c[2] - c[1]) / high) *
               smooth(0.025f, 0.07f, 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]);
    };
    const bool paintedSnow = snowNearTexels > 0.0f;
    std::vector<double> brightSum;   // summed-area table of brightSnow, (width+1) x (height+1)
    if (paintedSnow) {
        brightSum.assign(static_cast<size_t>(width + 1) * (height + 1), 0.0);
        for (uint32_t y = 0; y < height; ++y) {
            double row = 0;
            for (uint32_t x = 0; x < width; ++x) {
                row += brightSnow(colorAt(x, y));
                brightSum[static_cast<size_t>(y + 1) * (width + 1) + x + 1] = brightSum[static_cast<size_t>(y) * (width + 1) + x + 1] + row;
            }
        }
    }
    const auto brightNear = [&](uint32_t x, uint32_t y) {
        const uint32_t r = static_cast<uint32_t>(snowNearTexels + 0.5f);
        const size_t x0 = x > r ? x - r : 0, y0 = y > r ? y - r : 0, x1 = std::min(x + r + 1, width), y1 = std::min(y + r + 1, height);
        const size_t w1 = static_cast<size_t>(width) + 1;
        return static_cast<float>((brightSum[y1 * w1 + x1] - brightSum[y0 * w1 + x1] - brightSum[y1 * w1 + x0] + brightSum[y0 * w1 + x0]) /
                                  static_cast<double>((x1 - x0) * (y1 - y0)));
    };
    std::vector<float> laid;   // the cover laid out by sun, wind and ground shape (empty: the painted texel decides)
    if (paintedSnow && snowShape && snowShape->heightSide >= 2 && snowShape->span > 0 &&
        snowShape->height.size() >= static_cast<size_t>(snowShape->heightSide) * snowShape->heightSide) {
        // The share: painted snow, and blue-grey paint in the painting's shadows where bright snow lies within 100 m.
        std::vector<float> painted(static_cast<size_t>(width) * height), lit(painted.size());
        for (uint32_t y = 0; y < height; ++y) for (uint32_t x = 0; x < width; ++x) {
            const auto& c = colorAt(x, y);
            const float high = std::max({c[0], c[1], c[2], 0.004f});
            const float blueShade = smooth(0.02f, 0.10f, (c[2] - c[0]) / high) * smooth(-0.01f, 0.05f, (c[2] - c[1]) / high) *
                                    smooth(0.025f, 0.07f, 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]);
            const size_t i = static_cast<size_t>(y) * width + x;
            lit[i] = brightSnow(c);
            painted[i] = std::max({lit[i], shadedSnow(c) * smooth(0.02f, 0.12f, brightNear(x, y)), 0.75f * blueShade});
        }
        const std::vector<float> wide = snowBox(lit, static_cast<int>(width), static_cast<int>(height), static_cast<int>(2.0f * snowNearTexels + 0.5f));
        for (size_t i = 0; i < painted.size(); ++i) painted[i] *= smooth(0.01f, 0.05f, wide[i]);
        laid = snowLayout(painted, static_cast<int>(width), static_cast<int>(height), *snowShape);
        if (snowShape->ground) {   // what the shader puts where the painting has snow and none lies
            const std::vector<float> beside = snowBox(painted, static_cast<int>(width), static_cast<int>(height), static_cast<int>(snowNearTexels + 0.5f));
            double sum[3] = {0, 0, 0}, count = 0;
            for (uint32_t y = 0; y < height; ++y) for (uint32_t x = 0; x < width; ++x) {
                const size_t i = static_cast<size_t>(y) * width + x;
                const auto& c = colorAt(x, y);
                if (beside[i] < 0.05f || painted[i] > 0.05f || c[2] > c[0] + 0.02f) continue;   // water, shade and snow are not ground
                for (int k = 0; k < 3; ++k) sum[k] += c[static_cast<size_t>(k)];
                ++count;
            }
            const float fallback[3] = {0.24f, 0.23f, 0.17f};
            for (int k = 0; k < 3; ++k) snowShape->ground[k] = count > 100 ? static_cast<float>(sum[k] / count) : fallback[k];
        }
    }
    std::vector<uint8_t> result(static_cast<size_t>(width) * height * 4);
    snowRows(static_cast<int>(height), [&](int from, int to) {   // every texel stands alone
    for (uint32_t y = static_cast<uint32_t>(from); y < static_cast<uint32_t>(to); ++y) for (uint32_t x = 0; x < width; ++x) {
        const float u = (static_cast<float>(x) + 0.5f) / width, v = (static_cast<float>(y) + 0.5f) / height;
        const auto& c = colorAt(x, y);
        const float bright = std::max({c[0], c[1], c[2]});
        const float darkest = std::min({c[0], c[1], c[2]});
        const float saturation = (bright - darkest) / std::max(bright, 1e-10f);
        float snow = paintedSnow ? std::max(brightSnow(c), shadedSnow(c) * smooth(0.02f, 0.12f, brightNear(x, y)))
                                 : smooth(0.25f, 0.55f, smooth(0.15f, 0.03f, saturation) * smooth(0.42f, 0.62f, bright));
        if (!laid.empty()) snow = laid[static_cast<size_t>(y) * width + x];
        // Color is an import fallback for older maps, never fragment work.
        float grass = smooth(-0.02f, 0.06f, c[1] - c[0]) * smooth(0.22f, 0.40f, c[1]);
        float dirt = smooth(-0.02f, 0.06f, c[0] - c[1]) * smooth(0.22f, 0.45f, c[0]);
        // Judge green dominance relative to brightness so the same hue survives a baked shadow.
        const float greenHue = (c[1] - std::max(c[0], c[2])) / (bright + 1e-10f);
        const float darkBrown = smooth(0.0f, 0.06f, c[0] - c[1]) * smooth(0.05f, 0.12f, bright) * (1.0f - smooth(0.16f, 0.34f, bright));
        grass = std::max({grass, smooth(0.015f, 0.13f, greenHue), 0.5f * darkBrown});
        dirt = std::max(dirt, 0.5f * darkBrown);
        float rock = 1.0f - std::max(grass, dirt);
        const float water = smooth(0.0f, 0.08f, std::min(c[1], c[2]) - c[0]);
        rock += water; grass *= 1.0f - water; dirt *= 1.0f - water;
        const float total = rock + grass + dirt;
        grass /= total; dirt /= total;
        if (!materials.empty()) {
            const float px = u * (side - 1), py = v * (side - 1);
            const uint32_t ix = static_cast<uint32_t>(px), iy = static_cast<uint32_t>(py);
            float semanticGrass = 0, semanticDirt = 0;
            const std::mdspan<const float, std::dextents<size_t, 2>> grid(materials.data(), side, side);
            for (uint32_t dy = 0; dy < 2; ++dy) for (uint32_t dx = 0; dx < 2; ++dx) {
                const float w = (dx ? px - ix : 1.0f - (px - ix)) * (dy ? py - iy : 1.0f - (py - iy));
                const size_t row = std::min(iy + dy, side - 1);
                const size_t col = std::min(ix + dx, side - 1);
                const float m = grid[row, col];
                semanticGrass += m == 1 ? w : 0;
                semanticDirt += sandProfile && m == 2 ? w : 0;
            }
            const float semantic = semanticGrass + semanticDirt;
            grass = grass * (1.0f - semantic) + semanticGrass;
            dirt = dirt * (1.0f - semantic) + semanticDirt;
            if (!paintedSnow) snow *= 1.0f - semantic;   // the painted map is the truth for snow, as for the trees
        }
        float concrete = 0;
        if (!control.empty()) {
            const size_t i = (static_cast<size_t>(std::min(static_cast<uint32_t>(v * controlSide), controlSide - 1)) * controlSide +
                                     std::min(static_cast<uint32_t>(u * controlSide), controlSide - 1)) * 4;
            const float sum = static_cast<float>(control[i]) + control[i+1] + control[i+2] + control[i+3];
            if (sum > 0) {
                grass = control[i+1] / sum; dirt = control[i+2] / sum; concrete = control[i+3] / sum;
                snow = 0;
            }
        }
        // Snow is additive over the (1 - snow) remainder, as the runtime classifier did.
        grass *= 1.0f - snow; dirt *= 1.0f - snow;
        const size_t i = (static_cast<size_t>(y) * width + x) * 4;
        const float w[] = {grass, dirt, snow, concrete};
        // Quantization must not turn a convex material blend into negative rock.
        unsigned remaining = 255;
        for (size_t k = 0; k < 4; ++k) {
            const unsigned q = std::min(k == 2 ? 255u : remaining, static_cast<unsigned>(std::lround(std::clamp(w[k], 0.0f, 1.0f) * 255)));
            result[i+k] = static_cast<uint8_t>(q); if (k != 2) remaining -= q;
        }
    }
    });
    return result;
}
} // namespace mc2terrain
