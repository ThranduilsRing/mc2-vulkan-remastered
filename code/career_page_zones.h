#pragma once
// The zones of the month: where the company can jump to, what it costs, and the way to the contracts.
#include "career_preview.h"
#include "career_travel.h"
#include "career_zones_game.h"

namespace mc2::career {
inline std::size_t& zoneTarget() { static std::size_t shown = 0; return shown; }
inline const Zone* targetZone(const std::vector<Zone>& zs) { return zs.empty() ? nullptr : &zs[zoneTarget() % zs.size()]; }
inline std::vector<std::string> zonesPageLines() {
    std::vector<std::string> out;
    if (!LogisticsData::instance || !LogisticsData::instance->career.active()) return {"No company yet."};
    const auto& state = LogisticsData::instance->career;
    const auto zs = zg::zoneList(state);
    out.push_back(std::format("WAR ZONES | month {} | {}", zg::month(state) + 1, state.company));
    out.push_back(std::format("C-Bills: {} | Day: {} | now at {}", LogisticsData::instance->getCBills(), state.day, zg::nameOf(state.location)));
    const Zone* target = targetZone(zs);
    for (const auto& z : zs) {
        std::string line = std::format("{}{} | level {} of 6", &z == target ? "> " : "  ", zg::nameOf(z.system), z.level);
        if (!z.sideA.empty()) line += std::format(" | {} against {}", z.sideA, z.sideB);
        if (z.system == state.location) line += " | you are here";
        else if (const auto route = findRoute(state.location, z.system)) line += std::format(" | jump {} days, {} C-Bills", route->days, route->cost);
        out.push_back(std::move(line));
    }
    if (zs.empty()) out.push_back("No system is at war this month.");
    else if (!zg::zoneAt(state, state.location)) out.push_back("The company stands outside a zone: it is offered small contracts only.");
    if (!previewNotice().empty()) out.push_back(previewNotice());
    return out;
}
inline const char* zonesPagePrimary() {
    if (!LogisticsData::instance) return "";
    const auto& state = LogisticsData::instance->career;
    const auto zs = zg::zoneList(state);
    const Zone* target = targetZone(zs);
    return target && target->system != state.location && (state.phase == Phase::board || state.phase == Phase::settled) ? "JUMP" : "";
}
inline const char* zonesPageOrder() { return "NEXT ZONE"; }
inline const char* zonesPageCancel() { return "CONTRACTS"; }
inline Action zonesPagePress() {
    previewNotice().clear();
    if (!LogisticsData::instance) return Action::none;
    auto& data = *LogisticsData::instance;
    const auto zs = zg::zoneList(data.career);
    const Zone* target = targetZone(zs);
    if (!target) return Action::none;
    const std::string to = target->system;
    previewNotice() = data.travelCareer(to);
    if (previewNotice().empty()) previewNotice() = "Jumped to " + zg::nameOf(to) + ".";
    if (data.hubSaveFailed) previewNotice() += " The autosave failed: this change is not saved yet.";
    return Action::none;
}
inline void zonesPageToContracts() { previewNotice().clear(); pageName() = "offers"; }
inline void zonesPageNext() { previewNotice().clear(); ++zoneTarget(); }
}  // namespace mc2::career
