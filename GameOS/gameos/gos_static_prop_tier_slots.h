#pragma once
// Retained type-indexed slots for the static-prop LOD persistent tiers (replaces a per-feed
// std::unordered_map). Single-threaded: owned by mc2_color_prop_island_get_frame_feed (render thread).
// Slots only grow; reset() clears just the entries touched since the last reset.
#include <cstddef>
#include <cstdint>
#include <vector>

template <typename Exact, typename Blend>
class PropTierSlots {
public:
    struct Tier { const Exact* exact = nullptr; const Blend* blend = nullptr; };
    static constexpr uint32_t kMaxTypeId = 1u << 20;

    void reset() {
        for (uint32_t tid : touched_) slots_[tid] = Tier{};
        touched_.clear();
    }
    // Last assignment wins. Returns false (no store) only when tid >= kMaxTypeId.
    bool set(uint32_t tid, const Exact* exact, const Blend* blend) {
        if (tid >= kMaxTypeId) return false;
        if (tid >= slots_.size()) slots_.resize(static_cast<size_t>(tid) + 1);
        Tier& s = slots_[tid];
        if (!s.exact && !s.blend) touched_.push_back(tid);
        s = Tier{exact, blend};
        return true;
    }
    const Tier* find(uint32_t tid) const {
        if (tid >= slots_.size()) return nullptr;
        const Tier& s = slots_[tid];
        return (s.exact || s.blend) ? &s : nullptr;
    }
    template <typename F> void forEach(F&& f) const {
        for (uint32_t tid : touched_) f(tid, slots_[tid]);
    }
private:
    std::vector<Tier> slots_;
    std::vector<uint32_t> touched_;
};
