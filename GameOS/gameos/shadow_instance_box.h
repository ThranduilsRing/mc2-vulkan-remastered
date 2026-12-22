// shadow_instance_box.h -- the world-space bounds of a prop type's local box under an instance transform, for the static shadow bake. Pure math, no Vulkan.
#pragma once

#include "shadow_bake_math.h"
#include "../../RenderCore/axis_convert.h"

#include <algorithm>

namespace mc2vk::shadow_bake_detail {

// World-space corners of a type's local box under an instance's transform: Stuff = (pos, 1) * M (row vector, M column-major), MC2 = (-x, z, y).
inline void instanceBox(const float m[16], const float mn[3], const float mx[3], mc2shadow::Vec3& lo, mc2shadow::Vec3& hi) {
    lo = {1e30f, 1e30f, 1e30f};
    hi = {-1e30f, -1e30f, -1e30f};
    for (int c = 0; c < 8; ++c) {
        const float v[3] = {(c & 1) ? mx[0] : mn[0], (c & 2) ? mx[1] : mn[1], (c & 4) ? mx[2] : mn[2]};
        float s[3];
        for (int j = 0; j < 3; ++j) s[j] = v[0] * m[4 * j + 0] + v[1] * m[4 * j + 1] + v[2] * m[4 * j + 2] + m[4 * j + 3];
        const mc2shadow::Vec3 w = mc2ToRender(mc2shadow::Vec3{s[0], s[1], s[2]});
        lo = {(std::min)(lo.x, w.x), (std::min)(lo.y, w.y), (std::min)(lo.z, w.z)};
        hi = {(std::max)(hi.x, w.x), (std::max)(hi.y, w.y), (std::max)(hi.z, w.z)};
    }
}

}  // namespace mc2vk::shadow_bake_detail
