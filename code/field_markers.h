#pragma once

#include "field_guide.h"
#include "render_view.h"

namespace mc2 {

inline void trackFieldTarget(render_view::HudSnapshot& hud, const FieldGuide& guide,
                             const render_view::HudMover& row, int part, bool hidden) {
    // Resolve the part afresh at extraction. A designation is not a sensor
    // and cannot reveal a hidden unit, track a wreck or grant a weapon lock.
    if (guide.target > 0 && part == guide.target
        && row.active && row.detected && !hidden) {
        auto& pin = hud.fieldMarkers.emplace_back();
        pin.position = row.position;
        pin.primary = pin.visible = true;
        pin.description = row.name.empty() ? "Target" : row.name;
        pin.markerText = ">T";
    }
}

// Append navigation after resolving the live target, so a lost contact
// automatically hands the heading strip back to the selected point.
inline void addFieldPoints(render_view::HudSnapshot& hud, const FieldGuide& guide) {
    const bool tracking = !hud.fieldMarkers.empty();
    int slot = 0;
    for (const auto& point : guide.points) {
        ++slot;
        if (point.number <= 0 && !point.visible) continue;
        // The briefing can mark future destinations. In the field the
        // script controls when those places first appear on the map.
        // Mission text and script reals round world coordinates differently.
        for (auto& row : hud.objectives)
            if (std::abs(row.position.x - point.x) < 0.1f && std::abs(row.position.y - point.y) < 0.1f)
                row.visible = false;
        if (!point.visible) continue;
        auto& pin = hud.fieldMarkers.emplace_back();
        pin.position = {point.x, point.y, 0};
        pin.primary = !tracking && slot == guide.selected;
        pin.visible = true;
        pin.description = point.label;
        pin.markerText = (pin.primary ? ">" : "") + std::to_string(point.number > 0 ? point.number : slot);
    }
}

} // namespace mc2
