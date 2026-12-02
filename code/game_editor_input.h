#pragma once

namespace game_editor {
// Zero wheel must not touch the camera: the editor once called zoomValue(wheel * 20) every frame, which pinned the eye at minimum altitude.
inline int zoomDirection(float wheel) { return wheel > 0.f ? 1 : wheel < 0.f ? -1 : 0; }
// Leaving with unsaved edits asks first; an untouched document leaves at once.
inline bool exitNeedsConfirm(bool hasEdits) { return hasEdits; }
}
