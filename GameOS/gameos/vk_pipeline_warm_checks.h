// vk_pipeline_warm_checks.h -- the manifest checks of the pipeline warm-up that need no Vulkan device: the SPIR-V header scan and the stage-list shape.
// WHY: a manifest or seed is a file; every length and count in it is untrusted until checked, whether or not its device hash matches.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace mc2vk::warm {

// The driver may use threads of its own. Bound concurrent driver calls even on a
// large machine and leave two logical CPUs for loading and presentation. With two or fewer
// CPUs one worker (below-normal priority) still runs: otherwise every shader compiles on the
// main thread at first use and the loading picture stands still.
constexpr unsigned workerBudget(unsigned available) {
    if (available == 0) return 0;
    if (available <= 2) return 1;
    return available > 14 ? 12 : available - 2;
}

// All transitions run under the pool lock. The render owner and teardown
// compete for the same handle, so taking it must also empty the slot.
template<class Handle> struct ReplaySlot {
    enum class State { Dormant, Pending, Running, Finished };
    State state = State::Pending;
    Handle handle{};

    bool pending() const { return state == State::Pending; }
    bool running() const { return state == State::Running; }
    void defer() { state = State::Dormant; }
    bool request() {
        if (state != State::Dormant) return false;
        state = State::Pending;
        return true;
    }
    bool claimPending() {
        if (!pending() && state != State::Dormant) return false;
        state = State::Finished;
        return true;
    }
    void begin() { state = State::Running; }
    void finish(Handle value) { handle = value; state = State::Finished; }
    Handle take() { return std::exchange(handle, Handle{}); }
};

constexpr uint32_t kStageVertexBit = 0x1u, kStageFragmentBit = 0x10u, kStageComputeBit = 0x20u;   // VkShaderStageFlagBits

struct SpvReq { std::vector<uint32_t> caps; std::vector<std::string> exts; bool ok = true; };   // ok = false: the module's header is malformed

// Reads the capability and extension instructions up to OpMemoryModel. An instruction that has no room for its operand, runs past the module, or has a zero
// word count makes the module malformed (ok = false); nothing past it is read.
inline SpvReq scanSpv(const std::vector<uint32_t>& w) {
    SpvReq r; size_t i = 5;
    if (w.size() < 5) { r.ok = false; return r; }
    while (i < w.size()) {
        const uint32_t op = w[i] & 0xffff, n = w[i] >> 16;
        if (!n || i + n > w.size()) { r.ok = false; break; }
        if (op == 17) {   // OpCapability: one operand
            if (n < 2) { r.ok = false; break; }
            r.caps.push_back(w[i + 1]);
        } else if (op == 10) {   // OpExtension: a literal string
            if (n < 2) { r.ok = false; break; }
            r.exts.emplace_back(reinterpret_cast<const char*>(&w[i + 1]), strnlen(reinterpret_cast<const char*>(&w[i + 1]), (n - 1) * 4));
        } else if (op == 14) return r;   // OpMemoryModel ends the capability header
        i += n;
    }
    r.ok = false;   // the header never reached OpMemoryModel
    return r;
}

// nullptr when the stage list has the shape a replay indexes: a compute recipe has exactly one compute stage, a graphics recipe at least one stage and none compute.
inline const char* stageShapeProblem(bool compute, const std::vector<uint32_t>& stages) {
    if (compute) return (stages.size() == 1 && stages[0] == kStageComputeBit) ? nullptr : "compute_stages";
    if (stages.empty()) return "no_stages";
    for (const uint32_t s : stages) if (s & kStageComputeBit) return "stage_mix";
    return nullptr;
}

}  // namespace mc2vk::warm
