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
    float depth = .36f, rim = .085f, scallop = .06f, ejecta = 2.6f;
    float parallax = 1.f, normal = 1.f, soot = .65f, rubble = .3f;
    float flash = 4.f, plasma = 2.6f, smoke = .65f, sparks = 3.f;
    float cellFrequency = 15.f, cellDamping = .4f, cellWidth = .033f, duration = .7f;
    float acRadius = .42f, ppcRadius = .52f, lrmRadius = .19f, spread = .48f;
    float jet[4] = {.11f, .045f, .075f, .03f}; // radius, flare, cell bulge, minimum radius
    float cone[4] = {.023f, .145f, .8f, .5f}; // cone base, angle, damping, phase swing
    float motion[4] = {.9f, .35f, .2f, 5.f}; // phase speed, expansion, diamond expansion, cooling
    float warm[4] = {1.f, .32f, .05f, .18f}; // fire RGB, plasma minor channel
    float compression[4] = {7.f, 3.3f, 1.8f, .52f}; // compression RGB, plasma green
    float fire[4] = {1.f, 3.f, 4.f, .02f}; // rise, axial shape, decay, minimum footprint
    float dust[4] = {1.5f, 4.f, 3.f, 1.f}; // rise, noise XY, noise Z, decay
    float spark[4] = {17.f, 64.f, 3.f, 80.f}; // count, sharpness, speed, ring sharpness
    float sparkColor[4] = {1.f, .6f, .16f, 8.f}; // RGB, axial falloff
    float geology[4] = {5.f, 2.5f, 3.5f, .15f}; // rim noise scales, rubble scale, ray brightness
    float rays[4] = {10.4f, 4.f, .12f, .88f}; // terrain 11 rays: frequency, offset, floor, gain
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
