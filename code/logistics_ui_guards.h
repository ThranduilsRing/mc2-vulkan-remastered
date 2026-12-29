// code/logistics_ui_guards.h
//
// HIGH-1219 logistics UI UB: fixed arrays vs component counts, uninitialised buffers, signed sentinels.
// Pure helpers so the bounds rules are proven offline (tests/unit/test_logistics_ui_ub_guards.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mc2::logistics_ui {

// getAllComponents / getVehicles / getHelicopters return NEED_BIGGER_ARRAY and leave the FULL count in the
// in/out argument when the array was too small; only the first `capacity` slots were written.
inline int clampListCount(int reportedCount, int capacity)
{
    return std::clamp(reportedCount, 0, capacity);
}

// Equipment slot bytes: 255 means "none". Stored in a plain `char` (signed on MSVC) the sentinel becomes -1 and
// `!= 255` never matches, so inventory[-1] is read. The byte must be held and compared as unsigned.
inline bool equipmentSlotPresent(int slotByte)
{
    return static_cast<unsigned char>(slotByte) != 255u;
}

// compbas.csv Ammo[] scratch table: index must be a row counter / Ammo column inside 0..capacity-1.
inline bool ammoIndexValid(long index, int capacity)
{
    return index >= 0 && index < capacity;
}

// #57/#61: the mech lab stats panel colours the range text by LogisticsComponent::getRangeType(): 0 short, 1 medium,
// 2 long, 3 NO_RANGE. A part without a range (jump jet, armor, heat sink, sensor, ECM, probe, ammo) has 3, and a
// 3-entry table read at 3 fast-fails the hardened STL (0xC0000409, no crash bundle). Anything outside 0..2 gets `fallback`.
inline std::uint32_t rangeTextColor(int rangeType, std::uint32_t fallback)
{
    static constexpr std::array<std::uint32_t, 3> kRangeColors = {0xff6e7c00u, 0xff005392u, 0xffa21600u};
    if (rangeType < 0 || rangeType >= static_cast<int>(kRangeColors.size()))
        return fallback;
    return kRangeColors[static_cast<std::size_t>(rangeType)];
}

// The campaign ribbons/medals are tied to the shipping campaign's mission numbers (0..8 Steiner, 9..16 Liao, 17..23
// Davion). A mod campaign reusing those positions, or shipping its own campaign.fit, must not earn them: only the
// stock campaign file with no mod mounted qualifies (mountedModId empty = stock, as game_rules.h stockCampaignFor).
inline bool isShippingCampaign(std::string_view campaignFile, std::string_view mountedModId)
{
    if (!mountedModId.empty()) return false;
    std::string n(campaignFile);
    for (char& c : n) c = (c == '\\') ? '/' : static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
    constexpr std::string_view tail = "campaign/campaign.fit";
    if (n.size() < tail.size() || n.compare(n.size() - tail.size(), tail.size(), tail) != 0) return false;
    return n.size() == tail.size() || n[n.size() - tail.size() - 1] == '/';
}

// 1665: what closing the game on the result pages writes. Autosave = settle the open pages and run the end-of-mission save (the
// win's own, once: end() clears afterWin); FinalSave = the campaign's final result as well (a won last mission; a career keeps
// its own file, so none); None = multiplayer, a loss, an abort, or a mission whose end already ran.
enum class QuitSave { None, Autosave, FinalSave };
inline QuitSave quitSaveChoice(bool multiplayer, bool afterWin, bool finalWin, bool career)
{
    if (multiplayer || (!afterWin && !finalWin)) return QuitSave::None;
    return (finalWin && !career) ? QuitSave::FinalSave : QuitSave::Autosave;
}

} // namespace mc2::logistics_ui
