#pragma once
// SHADERIZE-05 (MC2_HUD_VS_XFORM, default off): the HUD flush's per-vertex position passes, captured as one record per
// HUD call instead of being written into every vertex. The CPU path in gosRenderer::flushHUDBatch applies, in order:
//   1. mission HUD shrink   v = anchor + (v - anchor) * s          (hudAnchorForward, RenderCore/HudCanvasRemap.h)
//   2. 16:9 canvas remap    v = v * f + l
//   3. post offset          v = v + o                              (video panel corner anchor)
//   4. name-ink shift       y = y + iy                             (roster card text, iy = dy / sy)
// Each step is its own rounded float operation (the sim TUs build with /fp:precise and no FMA contraction), so the
// shader twins (shaders/vulkan/hud_xf_color.vert.slang, hud_xf_tex.vert.slang) mark the same sequence `precise` and
// the result is bit-identical. Keep the three in step: hudXformX/Y below is the reference both sides are tested against.
#include <cstdint>

namespace mc2 {

struct HudVsXform {
    enum : uint32_t { kScale = 1u, kCanvas = 2u, kPost = 4u, kInk = 8u };
    uint32_t flags = 0;
    float s = 1.0f, ax = 0.0f, ay = 0.0f;      // step 1
    float fx = 1.0f, fy = 1.0f, lx = 0.0f, ly = 0.0f;   // step 2
    float ox = 0.0f, oy = 0.0f;                // step 3
    float iy = 0.0f;                           // step 4 (y only)
    bool identity() const { return flags == 0; }
    friend bool operator==(const HudVsXform&, const HudVsXform&) = default;
};

inline float hudXformX(const HudVsXform& t, float x) {
    if (t.flags & HudVsXform::kScale)  x = t.ax + (x - t.ax) * t.s;
    if (t.flags & HudVsXform::kCanvas) x = x * t.fx + t.lx;
    if (t.flags & HudVsXform::kPost)   x += t.ox;
    return x;
}

inline float hudXformY(const HudVsXform& t, float y) {
    if (t.flags & HudVsXform::kScale)  y = t.ay + (y - t.ay) * t.s;
    if (t.flags & HudVsXform::kCanvas) y = y * t.fy + t.ly;
    if (t.flags & HudVsXform::kPost)   y += t.oy;
    if (t.flags & HudVsXform::kInk)    y += t.iy;
    return y;
}

} // namespace mc2
