#pragma once
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace game_editor {
// Zero wheel must not touch the camera: the editor once called zoomValue(wheel * 20) every frame, which pinned the eye at minimum altitude.
inline int zoomDirection(float wheel) { return wheel > 0.f ? 1 : wheel < 0.f ? -1 : 0; }
// Leaving with unsaved edits asks first; an untouched document leaves at once.
inline bool exitNeedsConfirm(bool hasEdits) { return hasEdits; }

// A cut-off save's journal lies in the install or in the active mod; the map of its name is never opened while it is pending.
enum class PendingLayer { Install = 1, Mod = 2 };
struct PendingMap { std::string stem; PendingLayer layer; };
inline bool mapBlocked(const std::vector<PendingMap>& pending, std::string_view stem) {
    const auto same = [&](const std::string& other) {
        if (other.size() != stem.size()) return false;
        for (std::size_t i = 0; i < stem.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(other[i])) != std::tolower(static_cast<unsigned char>(stem[i]))) return false;
        return true;
    };
    for (const auto& map : pending)
        if (same(map.stem)) return true;
    return false;
}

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
