// stone_base.h -- 1161: the flat base under a stock stone model. Header-only (bdactor_type.cpp and the unit tests share it).
// A stock stone (rock_*) lies on a flat base wider than the stone itself; under clear shallow water that grey base reads as a pale bluish
// disc with straight edges beside the sand. Its nearly level triangles at the model's lowest height lie on or in the ground, so the drawn
// shape leaves them out. The vertices stay, and with them the gameplay box, the extents and what blocks a path.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace mc2_stone_base {

inline constexpr float kBand = 0.25f;   // wu over the model's lowest corner that still counts as the base
inline constexpr float kLevel = 0.95f;  // up share of the unit face normal of a nearly level, upward triangle (about 18 degrees)

// The stock stone appearances: rock_clump01 .. rock_vformation3 (the name test of staticRegIsNaturalBuildingName, any case).
inline bool isStockStone(std::string_view appearance)
{
    constexpr std::string_view prefix = "rock_";
    if (appearance.size() <= prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        const char c = appearance[i];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != prefix[i]) return false;
    }
    return true;
}

// One triangle in model space (x, y up, z): its three corners and the face normal the model was authored with.
struct Triangle {
    std::array<std::array<float, 3>, 3> corners;
    std::array<float, 3> normal;
};

// One entry per triangle, 1 = base, left out. Every LOD and the damage shape go through the same rule, so the base cannot come back when
// the LOD swaps. A model that is nothing but its base loses all of it and draws nothing.
inline std::vector<uint8_t> baseTriangles(std::span<const Triangle> triangles)
{
    std::vector<uint8_t> drop(triangles.size(), 0);
    float lowest = std::numeric_limits<float>::max();
    for (const Triangle& t : triangles)
        for (const auto& p : t.corners)
            if (std::isfinite(p[1])) lowest = std::min(lowest, p[1]);
    if (lowest == std::numeric_limits<float>::max()) return drop;
    for (size_t i = 0; i < triangles.size(); ++i) {
        const Triangle& t = triangles[i];
        if (!std::all_of(t.corners.begin(), t.corners.end(), [&](const auto& p) { return p[1] - lowest <= kBand; })) continue;
        const float length = std::sqrt(t.normal[0] * t.normal[0] + t.normal[1] * t.normal[1] + t.normal[2] * t.normal[2]);
        if (!(length > 1.0e-6f) || t.normal[1] < kLevel * length) continue;   // no normal, a side of the stone or facing down
        drop[i] = 1;
    }
    return drop;
}

// Leaves out of a triangle list the entries drop marks, keeping the others in author order. A drop list of another length changes
// nothing. Returns the number kept. TG_TypeShape::DropTypeTriangles runs its index list through it; the vertices are not touched.
template <class T>
size_t keepUndropped(std::vector<T>& list, std::span<const uint8_t> drop)
{
    if (drop.size() != list.size()) return list.size();
    size_t kept = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (!drop[i]) list[kept++] = list[i];
    list.resize(kept);
    return kept;
}

// True when no mesh of a cut stone has a triangle left (one entry per mesh node): it draws nothing and asks for no recipe. A shape with
// no mesh at all is not a cut stone and draws as before.
inline bool nothingLeftToDraw(std::span<const long> trianglesPerMesh)
{
    return !trianglesPerMesh.empty() && std::all_of(trianglesPerMesh.begin(), trianglesPerMesh.end(), [](long n) { return n <= 0; });
}

} // namespace mc2_stone_base
