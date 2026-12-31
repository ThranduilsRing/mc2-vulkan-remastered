#pragma once
#include <atomic>

namespace mc2::canopy {
// The panel can open before a map, during play or after a device rebuild.
// Only renderer startup can enable the optional Vulkan feature bits.
enum class State { Off, Unsupported, Waiting, Missing, Incompatible, Resources, Ordinary, Active };
inline std::atomic<State> status{State::Off};
inline std::atomic<bool> available{false};
constexpr State startup(bool updated, bool requested, bool features, bool rayQuery) {
    return !updated || !requested ? State::Off :
        features && rayQuery ? State::Waiting : State::Unsupported;
}
constexpr const char* reason(State state) {
    switch (state) {
    case State::Unsupported: return "Requires geometry, robust buffers, indirect draws and ray queries.";
    case State::Waiting: return "Waiting for a compatible mission.";
    case State::Missing: return "Missing or changed models, scans or cook, or no mission entry.";
    case State::Incompatible: return "Packet layout, target, device limit or render mode is incompatible.";
    case State::Resources: return "Could not prepare visibility buffers, scans or pipelines.";
    case State::Ordinary: return "Ordinary trees this frame. No eligible draw, sun data or capacity.";
    case State::Active: return "Restored leaves active.";
    default: return "Requires Remastered trees and a restart.";
    }
}
}
