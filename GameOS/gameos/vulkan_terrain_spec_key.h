#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <future>
#include <utility>

namespace mc2::terrain {
// Preserve every shader input, including road shading outside the lighting block.
// Two bits per field preserve 0/1/2 readiness, 0/1/3 detail and 0/2 visualMode.
struct TerrainSpecKey {
    uint64_t bits = 0;
    std::array<uint32_t, 3> formats{};
    // Mission-fixed quality states: bit 0 baked ground detail, 1 ground-AO shape, 2 ground-AO material, the pool light cap (_lightPad0) is read by no terrain shader, so it is not keyed.
    // Bit 3: flat cliff displacement (UBO concreteDetail bit 32, spec constant 37); kept out of the 0..3 concreteDetail field.
    // Bits 4..6: concreteDetail bits 4 (arid), 8 (authored-only biome cliff), 16 (no talus) that do not fit the 2-bit field; values() reassembles them into spec ID 28.
    // Bit 7: a scene debug view is active (spec ID 38 = 1); clear compiles the debug_view helpers out of the lit pipeline.
    uint32_t quality = 0;
    int32_t groundMask = -1;
    bool valid() const { return !(bits & (uint64_t{1} << 25)); }
    std::array<int32_t, 12> values() const {
        std::array<int32_t, 12> out{};
        for (unsigned i = 0; i < out.size(); ++i) out[i] = (bits >> (2 * i)) & 3u;
        out[8] |= static_cast<int32_t>((quality >> 4) & 7u) << 2;
        return out;
    }
    std::array<int32_t, 3> qualityValues() const {
        return {{static_cast<int32_t>(quality & 1u), static_cast<int32_t>((quality >> 1) & 1u), static_cast<int32_t>((quality >> 2) & 1u)}};
    }
    int32_t cliffFlat() const { return static_cast<int32_t>((quality >> 3) & 1u); }
    int32_t debugView() const { return static_cast<int32_t>((quality >> 7) & 1u); }
    int32_t lean() const { return static_cast<int32_t>((quality >> 8) & 511u); }   // bits 8..16: spec constant 39 (MC2_TERRAIN_LEAN class mask, tint), 0 the full ground shader
    TerrainSpecKey asLean(int mode) const { TerrainSpecKey k = *this; k.quality = (k.quality & ~(511u << 8)) | (static_cast<uint32_t>(mode & 511) << 8); return k; }
    bool operator==(const TerrainSpecKey&) const = default;
    bool operator!=(TerrainSpecKey b) const { return !(*this == b); }
};
template<class Ubo> TerrainSpecKey terrainSpecKey(const Ubo& u, bool planar = false, std::array<uint32_t, 3> formats = {}, bool debugView = false) {
    std::array<int32_t, 12> v{{u.colormapReady, u.useCement, u.useTransitionMask,
        u.cementDiagConnect, u.lightingEnabled, u.enableShadows, u.detailEnabled,
        u.detailReady, u.concreteDetail & ~32 & 3, u.visualMode, u.shorelineOn, u.shorelineHasMask}};
    TerrainSpecKey key{(uint64_t{static_cast<uint32_t>(u.csmDebugMode)} << 32) | (uint64_t{planar} << 24), formats};
    // Bit 64 (worn airfield) is not keyed: the shader tests it at run time, behind the mission mask (spec ID 49).
    if (u.concreteDetail < 0 || (u.concreteDetail & ~(32 | 64 | (7 << 7))) > 31) return {uint64_t{1} << 25}; // only the known concrete flag bits are carried
    for (unsigned i = 0; i < v.size(); ++i) {
        if (v[i] < 0 || v[i] > 3) return {uint64_t{1} << 25}; // generic preserves unsupported values
        // Both terrain fragments read ID 31 only inside shorelineOn == 1.
        // Keep validating unsupported values before folding this dead input.
        if (i == 11 && u.shorelineOn != 1) continue;
        key.bits |= static_cast<uint64_t>(v[i]) << (2 * i);
    }
    key.quality = (u.bakedDetail != 0 ? 1u : 0u) | (u.groundAoShape > 0.0f ? 2u : 0u) | (u.groundAoMaterial > 0.0f ? 4u : 0u) | ((u.concreteDetail & 32) != 0 ? 8u : 0u) | (static_cast<uint32_t>((u.concreteDetail >> 2) & 7) << 4) | (debugView ? 128u : 0u);
    return key;
}

// Render-owner table; the worker owns its callable and returns an owned pipe.
// Completion never selects a pipeline: selection uses this frame's exact key.
// Destruction drains before the island's shader/layout/device owners disappear.
template<class Pipe> class TerrainSpecVariants {
    struct Entry { TerrainSpecKey key; Pipe pipe; uint64_t used = 0; };
    struct Result { TerrainSpecKey key; uint64_t generation; Pipe pipe; };
    std::array<Entry, 4> entries_{};
    std::future<Result> pending_;
    TerrainSpecKey observed_{};
    unsigned stable_ = 0;
    uint64_t clock_ = 0, generation_ = 0;
    bool failed_ = false;
public:
    ~TerrainSpecVariants() { drain(); }
    // Caller must ensure GPU idle before destroying cached or pending pipelines.
    void drain() {
        if (pending_.valid()) { try { pending_.get(); } catch (...) {} }
        for (auto& e : entries_) e.pipe = {};
    }
    // Never blocks; completion from an old generation is retired by select().
    template<class Retire> void invalidate(Retire retire) {
        ++generation_; stable_ = 0;
        for (auto& e : entries_) if (e.pipe) retire(std::move(e.pipe));
    }
    bool compiling() const { return pending_.valid(); }
    bool failed() const { return failed_; }
    template<class Compile, class Retire, class Launch>
    Pipe* select(TerrainSpecKey key, bool enabled, Compile compile, Retire retire, Launch launch) {
        ++clock_;
        if (pending_.valid() && pending_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto result = pending_.get();
                if (result.generation == generation_) {
                    if (!result.pipe) failed_ = true;
                    else {
                        auto* dest = &entries_[0];
                        for (auto& e : entries_) if (!e.pipe || (dest->pipe && e.used < dest->used)) dest = &e;
                        if (dest->pipe) retire(std::move(dest->pipe));
                        dest->key = result.key; dest->pipe = std::move(result.pipe); dest->used = clock_;
                    }
                } else if (result.pipe) retire(std::move(result.pipe));
            } catch (...) { failed_ = true; }
        }
        if (!stable_ || key != observed_) { observed_ = key; stable_ = 1; }
        else if (stable_ < 30) ++stable_;
        if (!enabled || !key.valid()) return nullptr;
        for (auto& e : entries_) if (e.pipe && e.key == key) { e.used = clock_; return &e.pipe; }
        if (stable_ >= 30 && !failed_ && !pending_.valid()) {
            const auto generation = generation_;
            try {
                pending_ = launch([key, generation, compile = std::move(compile)]() mutable {
                    return Result{key, generation, compile()};
                });
                // A busy or disabled pool leaves the general shader active.
                // Back off instead of allocating a fresh task on every draw.
                if (!pending_.valid()) stable_ = 1;
            } catch (...) { failed_ = true; }
        }
        return nullptr;
    }
};
} // namespace mc2::terrain
