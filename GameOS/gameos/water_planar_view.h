#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include "../../shaders/include/water_planar.hglsl"

namespace mc2::waterplanar {
// Terrain lighting applies rain after the weather-adjusted sun/ambient sum.
inline float weatherLight(float sun, float ambient, float rain) {
    return (sun + ambient) * (std::min)(rain, 1.0f);
}

// Reflection quality the water code runs at. options.cfg ReflectionQuality 0 (Off) is SKY-ONLY (level 1: no bake), never
// level 0, which drops the sky too. Otherwise the legacy tuning value stands.
inline int effectiveReflectionQuality(int option, int legacy) { return option <= 0 ? (std::min)(legacy, 1) : legacy; }
// High draws the live planar reflection; Low and Medium use the cheaper camera-independent bake.
inline bool livePlanar(int option) { return option >= 3; }

// What each baked Reflection quality level (options.cfg ReflectionQuality 1 Low, 2 Medium, 3 High; Off has no bake) asks
// of the reflection bake: its resolution divisor, whether static props are drawn into it, and how many ray-march steps
// the water shader takes through its height map.
struct BakePlan { int sizeDivisor; bool props; int marchSteps; };
// The shader march step count of the shipped bake; water_geom.frag falls back to this literal when debug.z is 0.
constexpr int kHighSteps = 8;
inline BakePlan bakePlan(int level) {
    switch (level < 1 ? 1 : level > 3 ? 3 : level) {
        case 1: return {4, false, 4};   // Low: quarter-size bake, terrain only
        case 2: return {2, true, 6};    // Medium: half-size bake with props
        default: return {1, true, kHighSteps};   // High: the shipped bake
    }
}
// The value the water UBO carries in WaterFsParams::debug[2] (shader F.debug.z) for a plan.
inline float uploadedDebugZ(const BakePlan& plan) { return static_cast<float>(plan.marchSteps); }
inline int bakeSize(int fullSize, const BakePlan& plan) { return (std::max)(1, fullSize / plan.sizeDivisor); }
// Float count of the reflection mask's horizontal scratch: two 8x8 block-flag grids (water_reflection_mask.comp indexes [0, 2 x blocks)).
constexpr unsigned long long maskScratchFloats(int w, int h) {
    return 2ull * static_cast<unsigned long long>((w + 7) / 8) * static_cast<unsigned long long>((h + 7) / 8);
}

enum class RebakeReason { None, Content, Drift, Reveal };
// Why a ready bake rebuilds. A plan without props draws no props, so a prop content revision or a registry generation
// change (tint, light and extent writes) cannot change it. `otherSource` = any non-prop key changed (terrain keys,
// water level, half map, lighting taps); flat-pad light changes are bounded refreshes like a reveal.
inline RebakeReason rebakeReason(const BakePlan& plan, bool propContentChanged, bool otherSource, bool drift,
                                 bool generationChanged, bool flatLightChanged, bool secondElapsed) {
    if ((propContentChanged && plan.props) || otherSource) return RebakeReason::Content;
    if (drift) return RebakeReason::Drift;
    if (((generationChanged && plan.props) || flatLightChanged) && secondElapsed) return RebakeReason::Reveal;
    return RebakeReason::None;
}

// Pixel bounds include every possible ripple lookup and bilinear neighbour.
inline std::array<int,4> paddedPixels(const float* ndc, int w, int h) {
    std::array<int,4> pixels{};
    for (int axis=0; axis<2; ++axis) {
        const int size=axis==0 ? w : h;
        const int pad=wp_reach_pixels(size, axis);
        pixels[axis]=std::clamp(static_cast<int>(std::floor((std::clamp(ndc[axis],-1.0f,1.0f)*0.5f+0.5f)*size))-pad,0,size);
        pixels[axis+2]=std::clamp(static_cast<int>(std::ceil((std::clamp(ndc[axis+2],-1.0f,1.0f)*0.5f+0.5f)*size))+pad,0,size);
    }
    return pixels;
}

// Same rectangle in the enlarged image's virtual scene pixels, including the rim.
inline std::array<int,4> livePixels(const float* ndc, int w, int h, int mode) {
    std::array<int,4> pixels{};
    for (int axis = 0; axis < 2; ++axis) {
        const int size = axis == 0 ? w : h;
        const int rim = wp_rim_pixels(size, axis, mode), pad = wp_reach_pixels(size, axis);
        const int full = wp_live_size(size, axis, mode);
        pixels[axis] = std::clamp(static_cast<int>(std::floor((std::clamp(ndc[axis], -1.0f, 1.0f) * 0.5f + 0.5f) * size)) + rim - pad, 0, full);
        pixels[axis+2] = std::clamp(static_cast<int>(std::ceil((std::clamp(ndc[axis+2], -1.0f, 1.0f) * 0.5f + 0.5f) * size)) + rim + pad, 0, full);
    }
    return pixels;
}

// MC2_VK_WATER_MASK's high bits are independent attribution switches; low bits
// still select the exact mask implementation. 503 = 15% rim, no scissor/mask,
// all terrain/props + fast stages. Near/far attribution is separate (512/1024).
struct LimitDebug {
    int bits;
    bool reference() const { return (bits & 16) != 0; }
    int rimMode() const { return (bits & 2048) ? 2 : reference() ? 1 : 0; }
    bool noScissor() const { return (bits & 32) != 0; }
    bool noMask() const { return (bits & 64) != 0; }
    bool keepTerrain() const { return (bits & 128) != 0; }
    bool keepProps() const { return (bits & 256) != 0; }
    bool noNear() const { return (bits & 512) != 0; }
    bool noFar() const { return (bits & 1024) != 0; }
};

// Column-major, column-vector matrix, identical to the terrain/prop vertex
// shader uploads. Right multiplication reflects WORLD Z, before projection.
inline std::array<float, 16> reflectedWorldToClip(const float* main, float waterElevation) {
    std::array<float, 16> reflected{};
    std::copy_n(main, 16, reflected.begin());
    for (int row = 0; row < 4; ++row) {
        reflected[8 + row] = -main[8 + row];
        reflected[12 + row] = main[12 + row] + 2.0f * waterElevation * main[8 + row];
    }
    return reflected;
}

// Mirror determinant is -1: a culling pipeline reverses its authored front
// face exactly once. A double-sided terrain pipeline remains double-sided.
inline constexpr bool reversesWinding = true;

// NDC rectangle the reflection pass can touch (its pixel scissor): x0,y0 .. x1,y1.
struct NdcRect {
    float x0, y0, x1, y1;
    float scaleX = 1, scaleY = 1, biasX = 0, biasY = 0;
    bool keepAll = false, noNear = false, noFar = false;
};
// Pixel scissor (x, y, w, h) in a pass of passW x passH pixels -> NDC, widened one pixel per side, clamped to [-1, 1].
// Same X/Y mapping as paddedPixels (ndc*0.5+0.5 times size).
inline NdcRect scissorNdcRect(int x, int y, int w, int h, int passW, int passH) {
    const auto ndc = [](int pixel, int size) { return std::clamp(2.0f * static_cast<float>(pixel) / static_cast<float>(size) - 1.0f, -1.0f, 1.0f); };
    return {ndc(x - 1, passW), ndc(y - 1, passH), ndc(x + w + 1, passW), ndc(y + h + 1, passH)};
}

struct View {
    std::array<float, 16> worldToClip;
    std::array<std::array<float, 4>, 6> planes{};
    float waterElevation;
    bool keepAll = false;

    // `rect` carries the live rim transform and replaces the four side planes
    // with the scissor edges. Without it the Low/Medium bake stays unchanged.
    View(const float* main, float water, const NdcRect* rect = nullptr)
        : worldToClip(reflectedWorldToClip(main, water)), waterElevation(water) {
        if (rect) {
            keepAll = rect->keepAll;
            for (int col = 0; col < 4; ++col) {
                float* m = worldToClip.data() + col * 4;
                m[0] = m[0] * rect->scaleX + m[3] * rect->biasX;
                m[1] = m[1] * rect->scaleY + m[3] * rect->biasY;
                // Debug only: extend reverse-Z depth faces by 10,000x, preserving
                // ordering. CPU planes below are disabled independently as well.
                if (rect->noNear) m[2] *= 0.0001f;
                if (rect->noFar) m[2] = m[2] * 0.9999f + m[3] * 0.0001f;
            }
        }
        // Native Vulkan clip volume: -w <= x,y <= w, 0 <= z <= w.
        // Reverse Z changes which depth face is near, not these half-spaces.
        for (int col = 0; col < 4; ++col) {
            const float* m = worldToClip.data() + col * 4;
            if (rect) {
                planes[0][col] = m[0] - rect->x0 * m[3];
                planes[1][col] = rect->x1 * m[3] - m[0];
                planes[2][col] = m[1] - rect->y0 * m[3];
                planes[3][col] = rect->y1 * m[3] - m[1];
            } else {
                planes[0][col] = m[3] + m[0];
                planes[1][col] = m[3] - m[0];
                planes[2][col] = m[3] + m[1];
                planes[3][col] = m[3] - m[1];
            }
            planes[4][col] = rect && rect->noFar ? 0.0f : m[2];
            planes[5][col] = rect && rect->noNear ? 0.0f : m[3] - m[2];
        }
    }

    bool intersects(std::array<float, 3> lo, const std::array<float, 3>& hi) const {
        if (keepAll) return true;
        if (wp_clip_distance(hi[2], waterElevation) < 0.0f) return false;
        lo[2] = (std::max)(lo[2], waterElevation);
        for (const auto& p : planes) {
            float distance = p[3];
            for (int axis = 0; axis < 3; ++axis)
                distance += p[axis] * (p[axis] >= 0.0f ? hi[axis] : lo[axis]);
            if (distance < 0.0f) return false;
        }
        return true;
    }
};

} // namespace mc2::waterplanar
