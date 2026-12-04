#pragma once
#include <string_view>

namespace game_editor {
// Zero wheel must not touch the camera: the editor once called zoomValue(wheel * 20) every frame, which pinned the eye at minimum altitude.
inline int zoomDirection(float wheel) { return wheel > 0.f ? 1 : wheel < 0.f ? -1 : 0; }
// Leaving with unsaved edits asks first; an untouched document leaves at once.
inline bool exitNeedsConfirm(bool hasEdits) { return hasEdits; }

struct ExitConfirmation {
    std::string_view closeReason;
    bool confirmed = false;

    void requestClose(std::string_view reason) {
        if (closeReason.empty()) closeReason = reason;
    }
    void cancel() { *this = {}; }
    bool accept() { confirmed = !closeReason.empty(); return !confirmed; }
    std::string_view takeClose() {
        if (!confirmed) return {};
        const auto reason = closeReason;
        cancel();
        return reason;
    }
};
}
