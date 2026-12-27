#pragma once
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace mc2terrain {
// The reflection view has its own GPU buffer and submission lifetime. Keep
// only the main view's last CPU payload so it need not solve the river again.
struct HeightPlaneInputs {
    uint64_t version;
    uint32_t side, waterLevelBits;
    int openSea, reverse;
    unsigned loads;
    bool flow;
    bool operator==(const HeightPlaneInputs&) const = default;
};

struct HeightPlanes {
    HeightPlaneInputs inputs{};
    std::vector<float> values;

    void capture(HeightPlaneInputs next, std::span<const float> heights, std::span<const float> sea,
                 std::span<const float> vx, std::span<const float> vy) {
        values.clear();
        // Bound the retained copy to 16 MiB on unusually large custom maps.
        const size_t n = heights.size();
        if (next.side < 2 || next.side > 1024 || n != size_t(next.side) * next.side || sea.size() != n ||
            (next.flow && (vx.size() != n || vy.size() != n))) return;
        inputs = next;
        values.resize(n * (next.flow ? 4 : 2));
        std::memcpy(values.data(), heights.data(), heights.size_bytes());
        std::memcpy(values.data() + n, sea.data(), sea.size_bytes());
        if (next.flow) {
            std::memcpy(values.data() + 2*n, vx.data(), vx.size_bytes());
            std::memcpy(values.data() + 3*n, vy.data(), vy.size_bytes());
        }
    }

    bool matches(HeightPlaneInputs next, std::span<const float> heights) const {
        // A version may repeat across missions. Even a single changed vertex
        // can join two bodies, so the strided AO fingerprint is insufficient.
        return !values.empty() && next == inputs && heights.size() == size_t(next.side) * next.side &&
               std::memcmp(values.data(), heights.data(), heights.size_bytes()) == 0;
    }
};
} // namespace mc2terrain
