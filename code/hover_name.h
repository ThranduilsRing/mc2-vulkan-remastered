#pragma once

#include "dcontact.h"
#include "../res/strings.res.h"
#include <algorithm>
#include <array>

namespace mc2 {
struct HoverNameRect { long left, top, right, bottom; };

constexpr HoverNameRect hoverNameBox(long x, long y, long width, long height, long screenW, long screenH)
{
    const long left = std::clamp(x + 16, 0L, (std::max)(0L, screenW - width));
    const long preferredY = y + 20 + height <= screenH ? y + 20 : y - height - 4;
    const long top = std::clamp(preferredY, 0L, (std::max)(0L, screenH - height));
    return {left, top, (std::min)(screenW, left + width), (std::min)(screenH, top + height)};
}

constexpr std::array<HoverNameRect, 4> hoverNameFrame(HoverNameRect r)
{
    return {{{r.left, r.top, r.right, r.top + 1}, {r.right - 1, r.top + 1, r.right, r.bottom - 1},
             {r.left, r.bottom - 1, r.right, r.bottom}, {r.left, r.top + 1, r.left + 1, r.bottom - 1}}};
}

// Contacts expose only the identification their sensor quality permits. Never
// read an appearance's cached name: it may be DEMO or a previous visual ID.
constexpr long hoverNameId(long contactStatus, float tonnage, long descId, bool vehicle = false)
{
    if (contactStatus == CONTACT_SENSOR_QUALITY_3) {
        if (vehicle) {
            if (tonnage <= 40) return IDS_SENSOR_LIGHT_VEHICLE;
            if (tonnage <= 65) return IDS_SENSOR_MEDIUM_VEHICLE;
            return IDS_SENSOR_HEAVY_VEHICLE;
        }
        if (tonnage < 40) return IDS_SENSOR_LIGHT_MECH;
        if (tonnage < 65) return IDS_SENSOR_MEDIUM_MECH;
        if (tonnage < 80) return IDS_SENSOR_HEAVY_MECH;
        return IDS_SENSOR_ASSAULT_MECH;
    }
    if (contactStatus == CONTACT_SENSOR_QUALITY_4 || contactStatus == CONTACT_VISUAL)
        return descId > 0 && descId != IDS_DEMO_MSG ? descId : 0;
    return 0;
}
} // namespace mc2
