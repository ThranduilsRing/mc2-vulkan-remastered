#pragma once
#include "math/glm_config.h"
#include <algorithm>
#include <cmath>

namespace mc2 {
struct AngularSphere {
    glm::vec3 position{};
    float heightDelta = 0, radius = 0;
    bool valid = false;
};
struct LastAngularTest : AngularSphere {
    bool outside = false;
    glm::vec3 objectCenter{};
};
inline thread_local LastAngularTest lastAngularTest;

// Every camera input the angular test reads. A cached verdict is stale when any of them changes, not only the
// projection: the first walk of a mission can see the final view matrix before the sphere-clip constants are set.
struct AngularCullView {
    glm::mat4 worldToClip{0.0f};
    glm::vec3 origin{}, i{}, j{}, k{};
    float vClip = 0, hClip = 0;
    bool operator==(const AngularCullView&) const = default;
};

// A sphere that holds a whole model box whatever the yaw of the building: it sits on the foot axis, lifted to the middle of the box
// height, and reaches the farthest corner. An unset box keeps the old sphere on the foot.
// The box is the DRAWN one, from the foot (drawn_box.h). A shape's minBox/maxBox start at its root node: off by that node's offset.
struct AngularBound { float lift = 0, radius = 0; };
// anyTurn: the model also tips about its foot (a falling tree), so the sphere stays on the foot and holds the box at any turn.
inline AngularBound angularBoundOfBox(const glm::vec3& minBox, const glm::vec3& maxBox, float extentRadius, bool anyTurn = false)
{
    if (!(minBox.x <= maxBox.x && minBox.y <= maxBox.y && minBox.z <= maxBox.z) || !std::isfinite(minBox.x + minBox.y + minBox.z + maxBox.x + maxBox.y + maxBox.z))
        return {0.0f, extentRadius};
    const float hx = std::max(std::fabs(minBox.x), std::fabs(maxBox.x));
    const float hz = std::max(std::fabs(minBox.z), std::fabs(maxBox.z));
    const float hy = 0.5f * (maxBox.y - minBox.y);
    if (anyTurn) {
        const float top = std::max(std::fabs(minBox.y), std::fabs(maxBox.y));
        return {0.0f, std::max(extentRadius, std::sqrt(hx * hx + top * top + hz * hz))};
    }
    const float r = std::sqrt(hx * hx + hy * hy + hz * hz);
    if (r <= 0.0f) return {0.0f, extentRadius};
    return {0.5f * (minBox.y + maxBox.y), r};
}

// What one placed object adds to its type's box: its own scale (HUD markers, the cliff wall), and how far from the foot the draw puts
// a part or a second copy of it.
struct DrawnPlacement { float scale = 1, reach = 0; };
// Overlapping placements of one type are drawn up to two layers of 0.3 % larger (separateOverlappingPlacement).
inline constexpr float kPlacementLayerGrow = 1.006f;
// The vertex shader moves a tree's crown by at most (1.5, 0.9) world units (tree_sway.slang).
inline constexpr float kLeafSwayReach = 1.75f;
// A scale works on each part about the part's own node; the node stays where it is. So a vertex moves out by (scale - 1) times its distance
// from that node, at most partReach (DrawnBox::part). The cliff wall scales about the foot, and there its parts stand on the foot.
// A scale of 0 or less means unscaled, as in the draw. A smaller scale keeps the full bound: only the preview draw applies it.
inline AngularBound placedBound(const AngularBound& type, float partReach, const DrawnPlacement& at)
{
    return {type.lift, type.radius + (std::max(1.0f, at.scale) * kPlacementLayerGrow - 1.0f) * partReach + at.reach};
}

// One out-of-line instantiation for both the prefilter and appearance visits.
template<class Frame>
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
inline bool angularSphereOutside(const glm::vec3& position, float heightDelta, float radius,
    const glm::vec3& cameraOrigin, Frame& frame, float vClipConstant, float hClipConstant)
{
    glm::vec3 cameraPos;
    cameraPos.x = -cameraOrigin.x;
    cameraPos.y = cameraOrigin.z;
    cameraPos.z = cameraOrigin.y;
    glm::vec3 objectCenter;
    objectCenter = position - cameraPos;
    objectCenter.z += heightDelta;
    frame.trans_to_frame(objectCenter);
    // Exact sphere against each side plane of the view: |lateral| - depth*tan(a) > r*sqrt(1 + tan(a)^2). A plane test, so it holds
    // for every depth, a centre beside or behind the camera included.
    const float vReach = radius * std::sqrt(1.0f + vClipConstant * vClipConstant);
    const float hReach = radius * std::sqrt(1.0f + hClipConstant * hClipConstant);
    const bool outside = fabs(objectCenter.z) - objectCenter.y * vClipConstant > vReach ||
        fabs(objectCenter.x) - objectCenter.y * hClipConstant > hReach;
    lastAngularTest.position = position;
    lastAngularTest.heightDelta = heightDelta;
    lastAngularTest.radius = radius;
    lastAngularTest.valid = true;
    lastAngularTest.outside = outside;
    lastAngularTest.objectCenter = objectCenter;
    return outside;
}
}
