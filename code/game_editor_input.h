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

// A cut-off save's journal lies in the install or in the active mod; it blocks the map of its name unless the FIT and the PAK the game
// would open both come from a layer above it. A stock pack below the journal does not rescue it (the player would edit the wrong map).
enum class PendingLayer { Install = 1, Mod = 2 };
struct PendingMap { std::string stem; PendingLayer layer; };
enum class MapSource { Missing = -1, Stock = 0, Install = 1, Mod = 2 };   // Stock = pack or FST; Install = loose file; Mod = the active mod
inline bool mapBlocked(const std::vector<PendingMap>& pending, std::string_view stem, MapSource fit, MapSource pak) {
    const auto same = [&](const std::string& other) {
        if (other.size() != stem.size()) return false;
        for (std::size_t i = 0; i < stem.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(other[i])) != std::tolower(static_cast<unsigned char>(stem[i]))) return false;
        return true;
    };
    for (const auto& map : pending)
        if (same(map.stem) && (static_cast<int>(fit) <= static_cast<int>(map.layer) || static_cast<int>(pak) <= static_cast<int>(map.layer))) return true;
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
