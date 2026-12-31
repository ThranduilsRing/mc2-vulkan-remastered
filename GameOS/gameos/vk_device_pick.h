// vk_device_pick.h - which Vulkan device the engine runs on. Pure (no Vulkan types) so a unit test can drive it.
// Order: MC2_VK_DEVICE (harness) > the preferred UUID saved by the player > the most device-local VRAM among accepted discrete devices,
// then among any accepted device. A layered device (Vulkan over another API, Mesa Dozen) is taken only when no accepted native device exists.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mc2vk::devpick {

inline constexpr uint32_t kDriverIdMesaDozen = 23;   // VK_DRIVER_ID_MESA_DOZEN (this header stays free of Vulkan includes)

struct Cand { std::string name; std::string uuid; bool accepted = false; bool discrete = false; uint64_t vram = 0; bool layered = false; };

enum class Why { None, Harness, Saved, Default };

struct Result {
    int index = -1;            // -1: no accepted device
    Why why = Why::None;
    bool hintMissed = false;   // MC2_VK_DEVICE named nothing accepted
    bool savedMissed = false;  // a preferred UUID was set and no accepted device has it
};

inline std::string lowerCopy(std::string v) { for (char& ch : v) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a'); return v; }

// `hint` is MC2_VK_DEVICE ("name" or "name@uuid", substring, case-insensitive); `preferredUuid` is the saved device UUID (exact, case-insensitive).
inline Result pick(const std::vector<Cand>& cands, std::string hint, std::string_view preferredUuid)
{
    Result r;
    bool nativeAccepted = false;
    for (const Cand& c : cands) nativeAccepted = nativeAccepted || (c.accepted && !c.layered);
    if (!hint.empty()) {
        std::string uuidWant;
        if (const size_t at = hint.find('@'); at != std::string::npos) { uuidWant = lowerCopy(hint.substr(at + 1)); hint.resize(at); }
        const std::string want = lowerCopy(hint);
        for (size_t i = 0; i < cands.size(); ++i)
            if (cands[i].accepted && lowerCopy(cands[i].name).find(want) != std::string::npos
                && (uuidWant.empty() || lowerCopy(cands[i].uuid).find(uuidWant) != std::string::npos)) { r.index = static_cast<int>(i); r.why = Why::Harness; return r; }
        r.hintMissed = true;
    }
    if (!preferredUuid.empty()) {
        const std::string want = lowerCopy(std::string(preferredUuid));
        for (size_t i = 0; i < cands.size(); ++i)
            if (cands[i].accepted && !(cands[i].layered && nativeAccepted) && lowerCopy(cands[i].uuid) == want) { r.index = static_cast<int>(i); r.why = Why::Saved; return r; }
        r.savedMissed = true;
    }
    for (const bool discreteOnly : {true, false}) {
        if (r.index >= 0) break;
        for (size_t i = 0; i < cands.size(); ++i)
            if (cands[i].accepted && !(cands[i].layered && nativeAccepted) && (cands[i].discrete || !discreteOnly) && (r.index < 0 || cands[i].vram > cands[static_cast<size_t>(r.index)].vram)) r.index = static_cast<int>(i);
    }
    if (r.index >= 0) r.why = Why::Default;
    return r;
}

}  // namespace mc2vk::devpick
