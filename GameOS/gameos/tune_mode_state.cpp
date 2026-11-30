#include "tune_mode_state.h"

namespace tune_mode {
namespace {
bool s_active = false;
ViewFrac s_view;
CameraPose s_pose;
}  // namespace

bool active() { return s_active; }
void setActive(bool on) { s_active = on; }
const ViewFrac& viewFrac() { return s_view; }
void setViewFrac(const ViewFrac& f) { s_view = f; }
const CameraPose& cameraPose() { return s_pose; }
void setCameraPose(const CameraPose& pose) { s_pose = pose; }
}  // namespace tune_mode
