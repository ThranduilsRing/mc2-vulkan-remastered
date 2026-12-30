#pragma once
// Tree gameplay bounds: line of sight and contact radii come from the STOCK collision shape, never from a render
// override or tree-maker chain (mirror of the building rule, commit 397053dff). Pure helpers so a unit test can pin them.
#include "math/glm_config.h"
#include <algorithm>

namespace mc2::treebounds {

// Shape the sim measures a tree with: the stock shape whenever any render-only shape could be installed.
template<class Shape>
const Shape* gameplayShape(const Shape* instanceShape, const Shape* stock, const Shape* stockDamage,
                           bool hasRenderOverride, bool destroyed)
{
    if (!hasRenderOverride)
        return instanceShape;
    return (destroyed && stockDamage) ? stockDamage : stock;
}

// A tree that has (or would have on main) a Tree Maker mapping keeps the intact stock extent in its radius, whatever chain kind or graphics option renders it.
inline float stockPinnedRadius(float obbRadius, float stockExtent, bool treeMakerMapped)
{
    return treeMakerMapped && stockExtent > obbRadius ? stockExtent : obbRadius;
}

// The pin is a property of what the RestoredLeaves-off path installs, so it takes no switch, snag or canopy input.
// With the switch off the installed chains are Tree Maker's; with it on they may be snag or canopy chains, so the probe of the Tree Maker import answers instead.
inline bool stockPinDecision(bool restoredLeaves, bool treeMakerEligible, bool anyChainInstalled, bool treeMakerProbeImports)
{
    return treeMakerEligible && (restoredLeaves ? treeMakerProbeImports : anyChainInstalled);
}

inline float gameplayRadius(float obbRadius, float shapeExtent)
{
    return obbRadius > shapeExtent ? obbRadius : shapeExtent;
}

// Largest distance from the origin to a corner of the shape box placed at `position` (MC2 y/z swap, root-node offset).
inline float obbRadius(const glm::vec3& position, const glm::vec3& minBox, const glm::vec3& maxBox,
                       const glm::vec3& nodeCenter, float radius)
{
    const float xs[2] = {minBox.x, maxBox.x}, zs[2] = {minBox.z, maxBox.z}, ys[2] = {minBox.y, maxBox.y};
    for (int top = 0; top < 2; ++top)
        for (int zi = 0; zi < 2; ++zi)
            for (int xi = 0; xi < 2; ++xi) {
                glm::vec3 c;
                c.x = position.x + xs[xi] + nodeCenter.x;
                c.y = position.y + zs[zi] + nodeCenter.z;
                c.z = position.z + ys[top ? 1 : 0] + nodeCenter.y;
                radius = std::max(radius, glm::length(c));
            }
    return radius;
}

}  // namespace mc2::treebounds
