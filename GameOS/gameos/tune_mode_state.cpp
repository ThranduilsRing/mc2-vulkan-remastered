#include "tune_mode_state.h"

namespace tune_mode {
namespace {
bool s_active = false;
ViewFrac s_view;
CameraPose s_pose;
}  // namespace

bool active() { return s_active; }
ImpactLook& impactLook() { static ImpactLook look; return look; }
void setActive(bool on) { s_active = on; }
const ViewFrac& viewFrac() { return s_view; }
void setViewFrac(const ViewFrac& f) { s_view = f; }
const CameraPose& cameraPose() { return s_pose; }
void setCameraPose(const CameraPose& pose) { s_pose = pose; }
bool activeSceneRect(int w, int h, int& x, int& y, int& bw, int& bh) { return s_active && sceneRect(w, h, s_view, x, y, bw, bh); }
}  // namespace tune_mode
