// load_status.h - the mission load's "what is it doing now" line, readable from any thread, written by the long steps.
//
// WHAT: one current step (shaders, textures, ...) with an optional done/total count, and the player-language text for it.
// WHY: the loading screen keeps presenting while the main thread waits on the driver or a worker; without a status line the
// moving screen would not say why the load is slow. Header-only and Vulkan-free so tests/unit can drive it.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace mc2::load {

enum class Step : std::uint8_t { None, Shaders, Textures, Terrain, Shadows, Models, Sky, Count };

struct StatusSnapshot {
    Step step = Step::None;
    std::uint32_t done = 0, total = 0;   // total == 0: the count is not known
};

namespace detail {
inline std::atomic<std::uint64_t> g_status{0};   // step (8) | done (28) | total (28): one word, so a reader never sees a torn count
constexpr std::uint64_t kCountMask = (1ull << 28) - 1;
}  // namespace detail

// Depth of open renderer frames (gos_RendererBeginFrame..EndFrame): a loading redraw must never start inside another frame.
inline std::atomic<int> g_rendererFrameDepth{0};

inline void setStatus(Step step, std::uint32_t done = 0, std::uint32_t total = 0) {
    const std::uint64_t d = done > detail::kCountMask ? detail::kCountMask : done;
    const std::uint64_t t = total > detail::kCountMask ? detail::kCountMask : total;
    detail::g_status.store((static_cast<std::uint64_t>(step) << 56) | (d << 28) | t, std::memory_order_relaxed);
}
inline StatusSnapshot status() {
    const std::uint64_t v = detail::g_status.load(std::memory_order_relaxed);
    StatusSnapshot s;
    s.step = static_cast<Step>(v >> 56);
    s.done = static_cast<std::uint32_t>((v >> 28) & detail::kCountMask);
    s.total = static_cast<std::uint32_t>(v & detail::kCountMask);
    return s;
}

// Marks a step for the span of one blocking call and restores the previous one after, so nested steps unwind correctly.
struct StatusScope {
    StatusSnapshot previous;
    explicit StatusScope(Step step, std::uint32_t done = 0, std::uint32_t total = 0) : previous(status()) { setStatus(step, done, total); }
    ~StatusScope() { setStatus(previous.step, previous.done, previous.total); }
    StatusScope(const StatusScope&) = delete;
    StatusScope& operator=(const StatusScope&) = delete;
};

// Player-language line for a step; empty for None. A count is appended only where the code knows the total.
inline std::string statusText(const StatusSnapshot& s) {
    const char* base = nullptr;
    switch (s.step) {
        case Step::Shaders: {   // one sentence with the count inside it
            if (s.total == 0) return "Preparing graphics for your card. Only the first time.";
            char line[96];
            std::snprintf(line, sizeof(line), "Preparing graphics for your card: %u of %u. Only the first time.", s.done > s.total ? s.total : s.done, s.total);
            return line;
        }
        case Step::Textures: base = "Loading textures"; break;
        case Step::Terrain: base = "Building terrain"; break;
        case Step::Shadows: base = "Preparing shadows"; break;
        case Step::Models: base = "Preparing models"; break;
        case Step::Sky: base = "Loading sky"; break;
        default: return {};
    }
    std::string out = base;
    if (s.total > 0) {
        char count[40];
        std::snprintf(count, sizeof(count), "  %u / %u", s.done > s.total ? s.total : s.done, s.total);
        out += count;
    }
    return out;
}

// The step the work AFTER a mission-load phase mark stands for (a mark names the phase just finished), used when no long step has
// claimed the status itself.
inline Step stepForPhase(std::string_view phase) {
    if (phase == "setup_tgl_ready" || phase == "mission_settings_ready" || phase == "terrain_data_ready" || phase == "terrain_config_ready")
        return Step::Terrain;
    if (phase == "terrain_ready" || phase == "mission_support_ready" || phase == "actor_spawn_ready" || phase == "texture_prewarm_ready")
        return Step::Models;
    if (phase == "terrain_objects_ready") return Step::Textures;
    // The shader step is claimed only by a pipeline that is really being created (with its count): a warm load's cache hits must not
    // read "first time only".
    if (phase == "gpu_finalize_ready") return Step::Models;
    return Step::None;
}

// What the screen shows: the status, but a change of STEP waits kDwellMs so a run of sub-second steps (a warm cache) reads as one steady line
// instead of flickering. Counts inside the shown step update at once.
class StatusDwell {
public:
    static constexpr std::uint64_t kDwellMs = 700;
    std::string show(std::string_view phase, std::uint64_t nowMs) {
        StatusSnapshot wanted = status();
        if (wanted.step == Step::None) wanted.step = stepForPhase(phase);
        if (wanted.step == shown_.step) { shown_ = wanted; return statusText(shown_); }
        if (shown_.step != Step::None && nowMs - since_ < kDwellMs) return statusText(shown_);
        shown_ = wanted; since_ = nowMs;
        return statusText(shown_);
    }
    void reset() { shown_ = {}; since_ = 0; }
private:
    StatusSnapshot shown_;
    std::uint64_t since_ = 0;
};

}  // namespace mc2::load
