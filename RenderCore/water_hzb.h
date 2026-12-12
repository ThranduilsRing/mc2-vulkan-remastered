#pragma once

#include <cstdint>
#include <span>

namespace mc2::water_hzb {
// Frame slots repeat. Only a successful main-view submit may publish a stamp.
struct Stamp {
    std::uint64_t frame{}, generation{};
    int width{}, height{};

    constexpr bool matches(std::uint64_t current, std::uint64_t resource, int w, int h) const {
        return frame && generation && generation == resource && frame == current &&
               w > 0 && h > 0 && width == w && height == h;
    }
};

// CPU oracle for one ceil-divided MIN level. Bounds are inclusive scene pixels
// rounded outwards over all displacement. Reversed Z uses the largest water Z.
struct Footprint {
    int left, top, right, bottom;
    float nearest;
    bool bounded; // false for uncertain displacement, near or camera-plane crossings
};

constexpr bool occluded(Footprint box, int width, int height, unsigned level,
                        std::span<const float> minima, float margin) {
    if (!box.bounded || !level || level >= 31 || !(margin >= 0) ||
        !(box.nearest > 0 && box.nearest <= 1) ||
        box.left < 0 || box.top < 0 || box.right < box.left || box.bottom < box.top ||
        box.right >= width || box.bottom >= height) return false;
    const auto stride = std::size_t{1} + ((width - 1) >> level);
    const auto rows = std::size_t{1} + ((height - 1) >> level);
    if (minima.size() != stride * rows) return false;
    const int first = box.left >> level;
    const int count = (box.right >> level) - first + 1;
    for (int y = box.top >> level; y <= (box.bottom >> level); ++y) {
        const auto row = minima.subspan(y * stride, stride);
        for (float z : row.subspan(first, count))
            if (!(z <= 1 && z > box.nearest + margin)) return false;
    }
    return true;
}
} // namespace mc2::water_hzb
