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
// One table for the three weapon range colours, shared by the mech lab stats, the mech lists, the unit panel and every
// loadout list. Each tone is at least 4.5:1 on black (WCAG AA); a weapon name shown in one carries its S, M or L letter.
inline constexpr std::array<std::uint32_t, 3> kWeaponRangeColors = {0xff9bb800u, 0xff3a8fd9u, 0xffff5c33u};
inline constexpr std::uint32_t kEquipmentTextColor = 0xffc29b00u;
inline constexpr std::array<char, 3> kWeaponRangeLetters = {'S', 'M', 'L'};
inline constexpr std::string_view kWeaponRangeLegend = "S Short  M Med  L Long";

inline std::uint32_t rangeTextColor(int rangeType, std::uint32_t fallback)
{
    if (rangeType < 0 || rangeType >= static_cast<int>(kWeaponRangeColors.size()))
        return fallback;
    return kWeaponRangeColors[static_cast<std::size_t>(rangeType)];
}

inline char weaponRangeLetter(int rangeType)
{
    if (rangeType < 0 || rangeType >= static_cast<int>(kWeaponRangeLetters.size()))
        return '\0';
    return kWeaponRangeLetters[static_cast<std::size_t>(rangeType)];
}

inline std::string weaponRangePrefixedName(int rangeType, std::string_view name)
{
    const char letter = weaponRangeLetter(rangeType);
    if (!letter)
        return std::string(name);
    std::string out;
    out.reserve(name.size() + 2);
    out += letter;
    out += ' ';
    out += name;
    return out;
}

// Shop list: the four data columns, heading-click sort (first click ascending, second reverses), and the row keys.
enum class ShopColumn { Tons = 0, Armor, Speed, Price };
inline constexpr int kShopDataColumnCount = 4;
inline const char* shopColumnLabel(ShopColumn column)
{
    switch (column) {
    case ShopColumn::Tons: return "TONS";
    case ShopColumn::Armor: return "ARMOR";
    case ShopColumn::Speed: return "SPEED";
    case ShopColumn::Price: return "PRICE";
    }
    return "";
}
struct ShopSort {
    ShopColumn column = ShopColumn::Tons;
    bool descending = false;
    bool active = false;
};
inline ShopSort shopSortAfterClick(ShopSort sort, ShopColumn column)
{
    if (sort.active && sort.column == column) {
        sort.descending = !sort.descending;
        return sort;
    }
    return ShopSort{column, false, true};
}
struct ShopRowKey {
    float tons = 0.f;
    int armor = 0;
    int speed = 0;
    int price = 0;
};
inline int shopCompare(const ShopRowKey& a, const ShopRowKey& b, ShopSort sort)
{
    int cmp = 0;
    switch (sort.column) {
    case ShopColumn::Tons: cmp = (a.tons < b.tons) ? -1 : (a.tons > b.tons ? 1 : 0); break;
    case ShopColumn::Armor: cmp = (a.armor < b.armor) ? -1 : (a.armor > b.armor ? 1 : 0); break;
    case ShopColumn::Speed: cmp = (a.speed < b.speed) ? -1 : (a.speed > b.speed ? 1 : 0); break;
    case ShopColumn::Price: cmp = (a.price < b.price) ? -1 : (a.price > b.price ? 1 : 0); break;
    }
    return sort.descending ? -cmp : cmp;
}
inline bool shopRowLess(const ShopRowKey& a, const ShopRowKey& b, ShopSort sort)
{
    return shopCompare(a, b, sort) < 0;
}

// Shop detail comparison: the selected storage 'Mech, else the heaviest owned one.
template <class WeightOf>
inline int heaviestOwnedIndex(int count, WeightOf weightOf)
{
    int best = -1;
    for (int i = 0; i < count; ++i)
        if (best < 0 || weightOf(i) > weightOf(best))
            best = i;
    return best;
}

inline std::string statDifference(int value, int reference)
{
    const int diff = value - reference;
    return (diff > 0 ? "+" : "") + std::to_string(diff);
}

// Help line: the selected unit's price and the C-Bills left after paying it.
inline std::string shopPriceHelpLine(int price, int cbills)
{
    if (price < 0) price = 0;
    const int left = cbills - price;
    if (left >= 0)
        return "Price " + std::to_string(price) + " C-Bills, " + std::to_string(left) + " left";
    return "Price " + std::to_string(price) + " C-Bills, " + std::to_string(-left) + " short";
}

// The shop list draws in the mcl_mdollar page's own face and colours.
inline constexpr const char* kShopFontFamily = "agency";
inline constexpr int kShopFontSize = 14;
inline constexpr std::uint32_t kShopHeaderColor = 0xffff8a00u;
inline constexpr std::uint32_t kShopNameColor = 0xffc66600u;
inline constexpr std::uint32_t kShopTextColor = 0xffffffffu;
inline constexpr std::uint32_t kShopDimColor = 0xff6b6b6bu;
inline constexpr std::uint32_t kShopSelectionColor = 0xff005392u;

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

} // namespace mc2::logistics_ui
