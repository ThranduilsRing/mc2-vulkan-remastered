// load_plan.h - the loading screen's progress bar value: the share of a mission load that is done.
//
// WHAT: the twelve phase marks in load order, each weighted by what it costs in a warm load, and a Bar that turns marks plus a true inner count
// (render prewarm families, shader pipelines once their total is known) into one never-falling fraction.
// WHY: the door-steering counter reaches 100 before the last, longest phase, so it cannot be a bar value.
// Single-threaded (window thread) and Vulkan-free so tests/unit can drive it.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

namespace mc2::load {

struct PlanPhase { std::string_view name; double weight; };   // weight: ms the phase takes in a warm load of mission 1

inline constexpr std::array<PlanPhase, 12> kPlan = {{
    {"setup_tgl_ready", 2}, {"mission_settings_ready", 9}, {"terrain_data_ready", 1726}, {"terrain_config_ready", 49},
    {"terrain_ready", 891}, {"actor_spawn_ready", 217}, {"terrain_objects_ready", 692}, {"texture_prewarm_ready", 13},
    {"mission_support_ready", 137}, {"gpu_finalize_ready", 54}, {"render_prewarm_ready", 1319}, {"mission_ready", 16},
}};
inline constexpr std::size_t kTimedPhase = 2;         // terrain_data_ready: its own steps end early, so time moves the bar
inline constexpr std::size_t kRenderPhase = 10;       // render_prewarm_ready: families and pipelines are counted
inline constexpr double kTimedCap = 0.9;              // the timed share never claims the last tenth of its phase
inline constexpr std::uint32_t kRenderFamilies = 11;  // the ten warm calls and finishLoading

struct BarStats { std::uint64_t longestStillMs = 0; double largestJumpPct = 0; std::uint32_t unknownMarks = 0, presents = 0; };

class Bar {
public:
    void begin(std::uint64_t nowMs) { *this = Bar{}; active_ = true; changeMs_ = phaseMs_ = nowMs; }
    void reset() { *this = Bar{}; }
    bool active() const { return active_; }

    // A mark names the phase just finished; an unknown name changes nothing, a known one out of order cannot move the bar back.
    void mark(std::string_view name, std::uint64_t nowMs) {
        std::size_t i = 0;
        while (i < kPlan.size() && kPlan[i].name != name) ++i;
        if (i == kPlan.size()) { ++stats_.unknownMarks; return; }
        if (i < done_) return;
        done_ = i + 1; inner_ = 0; phaseMs_ = nowMs;
    }
    void inner(double x) { inner_ = std::max(inner_, std::clamp(x > 0 ? x : 0.0, 0.0, 1.0)); }
    void family(std::uint32_t finished) { if (done_ == kRenderPhase) { families_ = finished; inner(double(finished) / kRenderFamilies); } }
    // total == 0: the pipelines still to make are not known, so the bar holds rather than invent a count. All pipelines made does not end the
    // phase (the families still load their data), so the count may lead the finished families by the one running family, no more.
    void shaders(std::uint32_t done, std::uint32_t total) {
        if (done_ == kRenderPhase && total) inner(std::min(double(std::min(done, total)) / total, double(families_ + 1) / kRenderFamilies));
    }

    double fraction(std::uint64_t nowMs) {
        double sum = 0, all = 0;
        for (std::size_t i = 0; i < kPlan.size(); ++i) {
            all += kPlan[i].weight;
            if (i < done_) sum += kPlan[i].weight;
        }
        if (done_ < kPlan.size()) {
            double in = inner_;
            if (done_ == kTimedPhase) in = std::max(in, std::min(kTimedCap, double(nowMs - phaseMs_) / kPlan[done_].weight));
            sum += kPlan[done_].weight * std::min(in, 1.0);
        }
        high_ = std::max(high_, sum / all);
        return high_;
    }

    // The draw reports the value it really put on the frame (a layout that had no room for the bar reports nothing); only a present that
    // then really reached the swapchain makes it the presented one, so skipped frames add their time to the next stall and jump.
    void drawn(double f) { pending_ = f; }
    void undrawn() { pending_ = -1; }
    double pending() const { return pending_; }   // -1: the last frame carried no bar
    // A frame showing f reached the display at nowMs (known only some time after the draw, so the caller keeps the sample until then).
    void presented(double f, std::uint64_t nowMs) {
        if (!active_ || f < 0) return;
        ++stats_.presents;
        if (f != shown_) {
            stats_.longestStillMs = std::max(stats_.longestStillMs, nowMs - changeMs_);
            stats_.largestJumpPct = std::max(stats_.largestJumpPct, (f - shown_) * 100.0);
            shown_ = f; changeMs_ = nowMs;
        }
    }
    // The end of the load: the time since the bar last moved, before the first present and after the last, counts as still.
    BarStats finish(std::uint64_t nowMs) const {
        BarStats s = stats_;
        s.longestStillMs = std::max(s.longestStillMs, nowMs - changeMs_);
        return s;
    }

private:
    bool active_ = false;
    std::size_t done_ = 0;
    std::uint32_t families_ = 0;
    double inner_ = 0, high_ = 0, shown_ = 0, pending_ = -1;
    std::uint64_t changeMs_ = 0, phaseMs_ = 0;
    BarStats stats_;
};

inline Bar g_bar;

// A drawn bar rides with the frame that carries it: main tags the next present, the present path settles that frame from its own windowed
// present result and completion time, main drains the settled frames into the Bar. A frame that is dropped, declined, offscreen or never
// returns settles nothing, so no later frame can be credited for it. Thread-safe: the present worker settles while main drains.
class FrameBars {
public:
    void tagNext(double fraction) { std::lock_guard g(m_); next_ = fraction; }
    double takeNext() { std::lock_guard g(m_); const double f = next_; next_ = -1; return f; }
    // shown = this frame's window queue present returned success (not offscreen, not parked, not failed).
    void settleBarSample(double tag, bool shown, std::uint64_t nowMs) {
        if (tag < 0 || !shown) return;
        std::lock_guard g(m_);
        shown_.push_back({tag, nowMs});
    }
    void drainInto(Bar& bar) {
        std::vector<Shown> take;
        { std::lock_guard g(m_); take.swap(shown_); }
        for (const Shown& s : take) bar.presented(s.fraction, s.ms);
    }
    void reset() { std::lock_guard g(m_); next_ = -1; shown_.clear(); }
private:
    struct Shown { double fraction; std::uint64_t ms; };
    std::mutex m_;
    double next_ = -1;
    std::vector<Shown> shown_;
};

inline FrameBars g_frames;

}  // namespace mc2::load
