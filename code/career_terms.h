#pragma once
// The four terms of a contract: points spent per track, and what each point is worth.
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mc2::career {
struct Terms { long pay = 0, salvage = 0, cover = 0, support = 0; };   // points spent per track

// The whole table: change a number here and nowhere else.
inline constexpr long termPoints = 4, termPointsTrusted = 5, termTrustedStanding = 2;
inline constexpr long termMaxPerTrack = 4;
inline constexpr long payPercentPerPoint = 10, coverPercentPerPoint = 20;   // salvage and support: one step per point

inline long points(long standing) { return standing >= termTrustedStanding ? termPointsTrusted : termPoints; }

inline bool termsLegal(const Terms& t) {
    for (const long v : {t.pay, t.salvage, t.cover, t.support}) if (v < 0 || v > termMaxPerTrack) return false;
    return true;
}
// Empty = fine. Each track is checked before anything is summed.
inline std::string refusal(const Terms& t, long budget) {
    if (!termsLegal(t)) return "At most 4 points on one term.";
    if (t.pay + t.salvage + t.cover + t.support > budget) return "You have " + std::to_string(budget) + " points.";
    return {};
}
inline long clampTrack(long v) { return std::clamp(v, 0L, termMaxPerTrack); }
// Rounded toward zero, in C-bills; 64 bits in between.
inline long payout(long base, const Terms& t) {
    return static_cast<long>(static_cast<std::int64_t>(base) * (100 + payPercentPerPoint * clampTrack(t.pay)) / 100);
}
inline long repairFee(long fee, const Terms& t) {   // what the company still pays
    return static_cast<long>(static_cast<std::int64_t>(fee) * (100 - coverPercentPerPoint * clampTrack(t.cover)) / 100);
}
inline long salvageSteps(const Terms& t) { return clampTrack(t.salvage); }
inline long supportSteps(const Terms& t) { return clampTrack(t.support); }

using TermRows = std::vector<std::pair<std::string, std::string>>;
inline TermRows toRows(const Terms& t) {
    return {{"Pay", std::to_string(t.pay)}, {"Salvage", std::to_string(t.salvage)},
            {"Cover", std::to_string(t.cover)}, {"Support", std::to_string(t.support)}};
}
// nullopt on a duplicate key, a malformed number or a value outside 0..4; a missing key is 0; other keys are not ours.
inline std::optional<Terms> fromRows(const TermRows& rows) {
    Terms t;
    bool seen[4] = {};
    for (const auto& [key, text] : rows) {
        const long Terms::* const slots[4] = {&Terms::pay, &Terms::salvage, &Terms::cover, &Terms::support};
        const char* const names[4] = {"Pay", "Salvage", "Cover", "Support"};
        for (int i = 0; i < 4; ++i) {
            if (key != names[i]) continue;
            if (seen[i]) return std::nullopt;
            seen[i] = true;
            if (text.empty() || text.size() > 9 || !std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) return std::nullopt;
            const long v = std::stol(text);
            if (v > termMaxPerTrack) return std::nullopt;
            t.*slots[i] = v;
        }
    }
    return t;
}
}
