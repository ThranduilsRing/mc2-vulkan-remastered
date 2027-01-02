#pragma once
// The contracts of the zone the company stands in, the frozen one, the debrief, and what the last settlement changed.
#include "career_preview.h"
#include "career_zones_game.h"

namespace mc2::career {
inline const ZoneOffer* zoneInfoOf(const std::vector<ZoneOffer>& info, const Contract& c) {
    for (const auto& z : info)
        if (z.contract.source.mission == c.source.mission && z.contract.source.mod == c.source.mod) return &z;
    return nullptr;
}
// The strength is what the zone asked for; the mission itself is not remixed yet, so it is said on the same line.
inline std::string strengthText(const ZoneOffer* z) {
    return z && !z->asAuthored ? std::format("planned {} %: played as authored until the remix is in", z->strength)
                               : "played as authored until the remix is in (100 %)";
}
inline std::vector<std::string> offersPageLines() {
    displayedOffer = {};
    if (!LogisticsData::instance || !LogisticsData::instance->career.active()) return {"No company yet."};
    auto& data = *LogisticsData::instance;
    const auto& state = data.career;
    std::vector<std::string> out;
    out.push_back(std::format("{} | C-Bills: {} | Day: {} | Reputation: {}", state.company, data.getCBills(), state.day, state.reputation));
    const auto zone = zg::zoneAt(state, state.location);
    out.push_back(zone ? std::format("{} | level {} of 6", zg::nameOf(state.location), zone->level)
                       : std::format("{} | outside a war zone: small contracts only", zg::nameOf(state.location)));
    const auto changes = zg::changeLines(state);
    if (state.phase == Phase::board || state.phase == Phase::settled) {
        const auto offers = data.careerOffers();
        const auto info = data.zoneOffers();
        if (offers.empty()) out.push_back("No contract is offered: no map fits the lightest mech you own.");
        for (std::size_t i = 0; i < offers.size(); ++i) {
            const auto& o = offers[i];
            const auto* z = zoneInfoOf(info, o);
            const bool shown = i == previewOffer() % offers.size();
            if (shown) displayedOffer = o;
            out.push_back(std::format("{}{} | {}{} | Pay {} | {} days | until day {}", shown ? "> " : "  ", shownTitle(state, o.source), o.source.employer,
                z && !z->against.empty() ? " against " + z->against : std::string(), z ? z->advertised : o.source.payout, o.days, z ? z->openUntil : 0));
        }
        if (!offers.empty()) out.push_back(strengthText(zoneInfoOf(info, shownOffer(offers))));
        if (state.phase == Phase::settled && changes.size() >= 2 && previewNotice().empty()) {
            out.push_back(changes[changes.size() - 2]);
            out.push_back(changes.back());
        }
    } else if (state.phase == Phase::ready) {
        const auto info = data.zoneOffers();
        out.push_back(std::format("Contract frozen: {} | {} | {} days", shownTitle(state, state.contract->source), state.contract->source.employer, state.contract->days));
        out.push_back(strengthText(zoneInfoOf(info, *state.contract)));
    } else if (state.phase == Phase::debrief) {
        out.push_back(std::format("Contract {}: {} | {}", state.contract->id, shownTitle(state, state.contract->source), state.result.won ? "Won" : "Not won"));
        out.push_back("CONTINUE settles it: the pay is paid and the level of the zone moves.");
    } else out.push_back("Awaiting mission debrief.");
    if (!previewNotice().empty()) out.push_back(previewNotice());
    if (out.size() > 8) out.erase(out.begin() + 2, out.begin() + 2 + static_cast<std::ptrdiff_t>(out.size() - 8));   // the notice is never the line that goes
    return out;
}
inline const char* offersPagePrimary() {
    if (!LogisticsData::instance) return "";
    const auto phase = LogisticsData::instance->career.phase;
    if (phase == Phase::debrief) return "CONTINUE";
    const char* label = previewPrimaryLabel();
    return std::string_view(label) == "PICK" ? "ACCEPT" : label;
}
inline const char* offersPageOrder() {
    const char* label = previewOrderLabel();
    return std::string_view(label) == "OTHER OFFER" ? "NEXT CONTRACT" : label;
}
inline const char* offersPageCancel() {
    if (!LogisticsData::instance) return "";
    const auto phase = LogisticsData::instance->career.phase;
    return phase == Phase::ready ? "CANCEL" : phase == Phase::board || phase == Phase::settled ? "ZONES" : "";
}
inline void offersPageCancelPress() {
    if (LogisticsData::instance && LogisticsData::instance->career.phase == Phase::ready) { previewCancelPress(); return; }
    previewNotice().clear();
    pageName() = "zones";
}
}  // namespace mc2::career
