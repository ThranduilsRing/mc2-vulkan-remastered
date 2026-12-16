#pragma once
// Retained type-indexed slots for the static-prop LOD persistent tiers (replaces a per-feed
// std::unordered_map). Single-threaded: owned by mc2_color_prop_island_get_frame_feed (render thread).
// Slots only grow; reset() clears just the entries touched since the last reset.
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

template <typename Exact, typename Blend>
class PropTierSlots {
public:
    struct Tier { const Exact* exact = nullptr; const Blend* blend = nullptr; };
    static constexpr uint32_t kMaxTypeId = 1u << 20;

    void reset() {
        for (uint32_t tid : touched_) {
            if (tid < kMaxTypeId) slots_[tid] = Tier{};
        }
        overflow_.clear();
        touched_.clear();
    }
    // Last assignment wins. All type ids are stored; always returns true.
    bool set(uint32_t tid, const Exact* exact, const Blend* blend) {
        if (tid >= kMaxTypeId) {
            auto [it, inserted] = overflow_.try_emplace(tid, Tier{exact, blend});
            if (inserted) touched_.push_back(tid);
            else it->second = Tier{exact, blend};
            return true;
        }
        if (tid >= slots_.size()) slots_.resize(static_cast<size_t>(tid) + 1);
        Tier& s = slots_[tid];
        if (!s.exact && !s.blend) touched_.push_back(tid);
        s = Tier{exact, blend};
        return true;
    }
    const Tier* find(uint32_t tid) const {
        if (tid >= kMaxTypeId) {
            auto it = overflow_.find(tid);
            return it == overflow_.end() ? nullptr : &it->second;
        }
        if (tid >= slots_.size()) return nullptr;
        const Tier& s = slots_[tid];
        return (s.exact || s.blend) ? &s : nullptr;
    }
    template <typename F> void forEach(F&& f) const {
        for (uint32_t tid : touched_) {
            f(tid, tid < kMaxTypeId ? slots_[tid] : overflow_.at(tid));
        }
    }
private:
    std::vector<Tier> slots_;
    std::unordered_map<uint32_t, Tier> overflow_;
    std::vector<uint32_t> touched_;
};
