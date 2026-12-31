// code/logistics_ui_guards.h
//
// HIGH-1219 logistics UI UB: fixed arrays vs component counts, uninitialised buffers, signed sentinels.
// Pure helpers so the bounds rules are proven offline (tests/unit/test_logistics_ui_ub_guards.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

// The one table of the three weapon range colours (0 short, 1 medium, 2 long), shared by the bay, the Mech Lab, the
// unit panel and the component lists. Each is at least 4.5:1 against black (the old olive and red were 4.2 and 2.5:1);
// the letter S, M or L before the weapon name carries the class for players who cannot tell the colours apart.
inline constexpr std::array<std::uint32_t, 3> kRangeColors = {0xffb4c830u, 0xff4da6ffu, 0xffff6a5au};
inline constexpr std::array<char, 3> kRangeLetters = {'S', 'M', 'L'};

// #57/#61: the mech lab stats panel colours the range text by LogisticsComponent::getRangeType(): 0 short, 1 medium,
// 2 long, 3 NO_RANGE. A part without a range (jump jet, armor, heat sink, sensor, ECM, probe, ammo) has 3, and a
// 3-entry table read at 3 fast-fails the hardened STL (0xC0000409, no crash bundle). Anything outside 0..2 gets `fallback`.
inline std::uint32_t rangeTextColor(int rangeType, std::uint32_t fallback)
{
    if (rangeType < 0 || rangeType >= static_cast<int>(kRangeColors.size()))
        return fallback;
    return kRangeColors[static_cast<std::size_t>(rangeType)];
}

// " (S)", " (M)" or " (L)" behind the name of a weapon of that range class; "" for anything else (no range, out of range).
inline std::string rangeLetterSuffix(int rangeType)
{
    if (rangeType < 0 || rangeType >= static_cast<int>(kRangeLetters.size()))
        return {};
    return std::string{' ', '(', kRangeLetters[static_cast<std::size_t>(rangeType)], ')'};
}

// WCAG contrast ratio of two opaque ARGB colours.
inline double relativeLuminance(std::uint32_t argb)
{
    const auto lin = [](std::uint32_t c) {
        const double s = static_cast<double>(c) / 255.0;
        return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin((argb >> 16) & 0xff) + 0.7152 * lin((argb >> 8) & 0xff) + 0.0722 * lin(argb & 0xff);
}

inline double contrastRatio(std::uint32_t fg, std::uint32_t bg)
{
    const double a = relativeLuminance(fg), b = relativeLuminance(bg);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

inline double contrastOnBlack(std::uint32_t argb)
{
    return contrastRatio(argb, 0xff000000u);
}

// Shop list name of a 'Mech that cannot be bought: light grey, 12:1 on the shop window's dark background.
inline constexpr std::uint32_t kShopDisabledTextColor = 0xffc7ccd4u;

// Shop list: one row per purchasable 'Mech, sortable by a column heading (first click up, second click turns it).
enum class ShopSort { Listed, Tons, Armor, Speed, Price };
struct ShopRow { std::size_t index; float tons; int armor; int speed; int price; };

inline void sortShopRows(std::vector<ShopRow>& rows, ShopSort by, bool descending)
{
    if (by == ShopSort::Listed)
        return;
    const auto key = [by](const ShopRow& r) -> double {
        switch (by) {
        case ShopSort::Tons: return r.tons;
        case ShopSort::Armor: return r.armor;
        case ShopSort::Speed: return r.speed;
        default: return r.price;
        }
    };
    std::stable_sort(rows.begin(), rows.end(), [&](const ShopRow& a, const ShopRow& b) {
        return descending ? key(a) > key(b) : key(a) < key(b);
    });
}

// A heading click: another column starts ascending, the same column turns the order.
inline void clickShopHeading(ShopSort& by, bool& descending, ShopSort clicked)
{
    descending = (by == clicked) ? !descending : false;
    by = clicked;
}

// "+40", "-5", "+0": the change from the owned 'Mech to the one on show.
inline std::string signedDelta(int delta)
{
    return (delta < 0 ? "-" : "+") + std::to_string(delta < 0 ? -static_cast<long long>(delta) : static_cast<long long>(delta));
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

// The result pages hold a window close back for BACK / EXIT. Whether the mission still stands behind them is no input: a won last mission
// is kept until the campaign closes, and its pages ask too.
struct ResultPages { bool results, movie, notice, skipAsk, asking, needsAsk; };
constexpr bool closeAskable(const ResultPages& p)
{
    return p.results && !p.movie && !p.notice && !p.skipAsk && (p.asking || p.needsAsk);
}

} // namespace mc2::logistics_ui
