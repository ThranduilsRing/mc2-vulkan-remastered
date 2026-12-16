// PRECOOK-03 S4b: presentation-only rebake, preserving Assimp float order.
#pragma once
#include "skin_rig.h"
#include <algorithm>
#include <cmath>

namespace mc2::skin {
struct RebakeVertex { float p[3], n[3]; };

inline RebakeVertex rebakeVertex(const float* p, const float* n,
                                 const float* off16, const float* rm16, float scale) {
    RebakeVertex result{};
    float localP[3], localN[3];
    for (int i = 0; i < 3; ++i) {
        const int r = i * 4;
        localP[i] = rm16 ? off16[r]*p[0] + off16[r+1]*p[1] + off16[r+2]*p[2] + off16[r+3] : p[i];
        localN[i] = rm16 ? off16[r]*n[0] + off16[r+1]*n[1] + off16[r+2]*n[2] : n[i];
    }
    for (int i = 0; i < 3; ++i) {
        const int r = i * 4;
        result.p[i] = (rm16 ? rm16[r]*localP[0] + rm16[r+1]*localP[1] + rm16[r+2]*localP[2] + rm16[r+3] : localP[i]) * scale;
        result.n[i] = rm16 ? rm16[r]*localN[0] + rm16[r+1]*localN[1] + rm16[r+2]*localN[2] : localN[i];
    }
    const float length = std::sqrt(result.n[0]*result.n[0] + result.n[1]*result.n[1] + result.n[2]*result.n[2]);
    if (length != 0) {
        const float inverse = 1.0f / length;
        for (float& component : result.n) component *= inverse;
    }
    return result;
}

// out(index, vertex) writes directly into the presentation buffer, without allocations.
// A rejected part leaves every bind vertex intact.
template<class Output>
bool rebakePart(const PartRec& part, const float* off16, const float* rm16,
                float scale, size_t vCount, Output out) {
    if (part.nrm.size() != part.pos.size()) return false;
    const size_t count = std::min(vCount, part.pos.size() / 3);
    for (size_t v = 0; v < count; ++v)
        out(v, rebakeVertex(part.pos.data() + v*3, part.nrm.data() + v*3,
                           off16 ? off16 : part.offset16, rm16, scale));
    return true;
}
} // namespace mc2::skin
