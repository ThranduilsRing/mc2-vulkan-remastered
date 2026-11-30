#pragma once
#include <algorithm>
// In-game tune mode (owner 11-29): the shared state between the ImGui tune panels (GuiRuntime/TuneMode.cpp), the present composite
// (gos_postprocess.cpp, which shrinks the 3D view into the central viewport) and the game camera (which publishes its pose for the
// statistics strip). Off by default; while off nothing here changes a frame.
namespace tune_mode {

// Central viewport as fractions of the output (left, top, width, height). Only read while active().
struct ViewFrac { float x = 0.f, y = 0.f, w = 1.f, h = 1.f; };

// The camera pose the bookmark format stores (code/gamecam.cpp saveBookmark).
struct CameraPose { bool valid = false; float pos[3] = {0.f, 0.f, 0.f}; float rot = 0.f, proj = 0.f, alt = 0.f; };

bool active();
// Live impact controls, shared by the tune panel and Vulkan frame upload.
struct ImpactLook {
    float normal = .55f, soot = 1.f, smoke = .08f, duration = 1.2f;
};
ImpactLook& impactLook();
void setActive(bool on);
const ViewFrac& viewFrac();
void setViewFrac(const ViewFrac& f);
const CameraPose& cameraPose();
void setCameraPose(const CameraPose& pose);

// Output-pixel rect of the scene inside the central viewport, keeping the full output's aspect (letterboxed in the
// viewport). Pure so the layout is testable; returns false when the inputs are degenerate.
inline bool sceneRect(int outW, int outH, const ViewFrac& f, int& x, int& y, int& w, int& h) {
    if (outW <= 0 || outH <= 0 || f.w <= 0.f || f.h <= 0.f) return false;
    const float vx = f.x * outW, vy = f.y * outH, vw = f.w * outW, vh = f.h * outH;
    const float scale = (vw / outW < vh / outH) ? vw / outW : vh / outH;
    w = static_cast<int>(outW * scale); h = static_cast<int>(outH * scale);
    x = static_cast<int>(vx + (vw - w) * 0.5f); y = static_cast<int>(vy + (vh - h) * 0.5f);
    x = std::clamp(x, 0, outW); y = std::clamp(y, 0, outH);
    w = std::clamp(w, 0, outW - x); h = std::clamp(h, 0, outH - y);
    return w > 0 && h > 0;
}

// The scene rect of a w x h surface while tune mode is active, else false: the box the game mouse normalizes against
// and the HUD draws into, so picking and HUD hit-tests work in the shrunk view.
bool activeSceneRect(int w, int h, int& x, int& y, int& bw, int& bh);

}  // namespace tune_mode
