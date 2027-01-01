// vk_pipeline_warm_checks.h -- the manifest checks of the pipeline warm-up that need no Vulkan device: the SPIR-V header scan and the stage-list shape.
// WHY: a manifest or seed is a file; every length and count in it is untrusted until checked, whether or not its device hash matches.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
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

// The id a shader module has everywhere (vk_render_infra.cpp hashBytes): FNV-1a 64 over its bytes. A file's shader whose bytes do not give its id is damaged.
inline uint64_t spvId(const std::vector<uint32_t>& words) {
    uint64_t h = 14695981039346656037ull;
    const auto* b = reinterpret_cast<const unsigned char*>(words.data());
    for (size_t i = 0; i < words.size() * sizeof(uint32_t); ++i) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

// One array a recipe stores beside the Vulkan struct whose count names it. Replay wires the array in and the driver reads `count` elements, so both must agree;
// `omittable`: the state may leave the array out (a dynamic viewport list has a count and no elements).
struct ArrayShape { uint64_t count; size_t stored; bool omittable = false; };
// nullptr when a recipe read from a file carries no pointer (capture always nulls them) and every count equals its array.
inline const char* recordShapeProblem(std::initializer_list<const void*> pointers, std::initializer_list<ArrayShape> arrays) {
    for (const void* p : pointers) if (p) return "serialized_pointer";
    for (const ArrayShape& a : arrays) if (a.count != a.stored && !(a.omittable && a.stored == 0)) return "array_count";
    return nullptr;
}
// Every specialization constant lies inside the data the driver is handed.
template<class MapEntry> inline bool specializationFits(const std::vector<MapEntry>& map, size_t dataSize) {
    for (const MapEntry& m : map) if (m.offset > dataSize || m.size > dataSize - m.offset) return false;
    return true;
}
// An attachment reference names an attachment of the pass, or none (VK_ATTACHMENT_UNUSED).
inline constexpr bool attachmentFits(uint32_t index, size_t attachments) { return index == ~0u || index < attachments; }

// A dynamic viewport or scissor is set per draw and the driver ignores the value in the create info, so a recipe must not key on it
// (VK_DYNAMIC_STATE_VIEWPORT = 0, VK_DYNAMIC_STATE_SCISSOR = 1).
template<class State, class Viewport, class Rect>
inline void dropDynamicViewportState(const std::vector<State>& dynamics, std::vector<Viewport>& viewports, std::vector<Rect>& scissors) {
    for (const State d : dynamics) {
        if (static_cast<int>(d) == 0) viewports.clear();
        if (static_cast<int>(d) == 1) scissors.clear();
    }
}
// The start filter: a scene pass (colour + normal) whose colour is one of the presets' scene formats but not this run's pair belongs to another preset.
// It stays in the record file and is not queued; a later change of the preset replays it on demand.
template<class Format>
inline bool otherPresetScene(const std::vector<Format>& colour, Format sceneColor, Format sceneNormal, std::initializer_list<Format> sceneColourFormats) {
    if (colour.size() != 2) return false;
    bool isSceneColour = false;
    for (const Format f : sceneColourFormats) isSceneColour = isSceneColour || colour[0] == f;
    return isSceneColour && !(colour[0] == sceneColor && colour[1] == sceneNormal);
}

// What start() does with a recipe list. Skip: a list recorded on another graphics chip is not replayed (Intel's compiler crashes on it, 0xC0000374); this session's list replaces it at the next save.
// Trusted: this device's own list, structure check only. Validate: a list of an older build, or the shipped seed, goes through validate(); the seed comes from another PC, so on Intel (0x8086) it is skipped too.
enum class ListUse { Trusted, Validate, Skip };
inline ListUse listUse(bool seed, bool stale, uint64_t listCapsHash, uint64_t deviceCapsHash, uint32_t vendorId) {
    if (seed) return vendorId == 0x8086u ? ListUse::Skip : ListUse::Validate;
    if (listCapsHash != deviceCapsHash) return ListUse::Skip;   // whatever the build age
    return stale ? ListUse::Validate : ListUse::Trusted;
}

}  // namespace mc2vk::warm
