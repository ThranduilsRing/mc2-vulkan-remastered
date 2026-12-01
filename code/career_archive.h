#pragma once
#include "career_state.h"
#include <format>

namespace mc2::career {
// Versioned optional block alongside LogisticsData's existing roster/save path.
// Read transactionally: malformed/future career data must not reset a company.
template<class File> bool archive(File& file, State& state, bool reading) {
    State value = state;
    if (reading && file.seekBlock("Career") != 0) { state = {}; return true; }
    if (!reading && file.writeBlock("Career") != 12) return false;
    auto number = [&](std::string_view key, long& n) {
        if (reading) return file.readIdLong(key, n) == 0;
        return file.writeIdLong(key, n) == static_cast<long>(std::format("l {} = {}\r\n", key, n).size());
    };
    auto text = [&](std::string_view key, std::string& s) {
        if (!reading) return s.size() < 512 && s.find_first_of("\"\r\n") == std::string::npos &&
            file.writeIdString(key.data(), s.c_str()) == static_cast<long>(std::format("st {} = \"{}\"\r\n", key, s).size());
        char buffer[512]{};
        if (file.readIdString(key, buffer, sizeof(buffer)) != 0) return false;
        s = buffer; return true;
    };
    long version = 1, phase = static_cast<long>(value.phase);
    long hasContract = value.contract ? 1 : 0, won = value.result.won ? 1 : 0;
    if (!number("Version", version) || version != 1 || !number("Phase", phase) ||
        phase < 0 || phase > 5 || !text("Company", value.company) || !text("Location", value.location) ||
        !number("Funds", value.funds) || !number("Reputation", value.reputation) ||
        !number("Day", value.day) || !number("Seed", value.seed) || !number("NextId", value.nextId) ||
        !number("HasContract", hasContract) || hasContract < 0 || hasContract > 1 ||
        !number("Won", won) || won < 0 || won > 1 || !number("Fees", value.result.fees)) return false;
    value.phase = static_cast<Phase>(phase); value.result.won = won != 0;
    if (reading) value.contract = hasContract ? std::optional<Contract>(Contract{}) : std::nullopt;
    if (hasContract) {
        auto& c = *value.contract;
        long approved = c.source.approved ? 1 : 0;
        if (!number("ContractId", c.id) || !number("Days", c.days) ||
            !number("Payout", c.source.payout) || !number("Approved", approved) || approved < 0 || approved > 1 ||
            !text("Mod", c.source.mod) || !text("Mission", c.source.mission) ||
            !text("Fingerprint", c.source.fingerprint) || !text("Employer", c.source.employer) ||
            !text("Objective", c.source.objective) || c.id < 1 || c.id != value.nextId - 1 ||
            c.days < 1 || c.days > 365 || c.source.payout < 0 || c.source.payout > 100000000 ||
            c.source.mission.empty() || c.source.fingerprint.empty()) return false;
        c.source.approved = approved != 0;
    }
    long pilotCount = static_cast<long>(value.pilots.size()), mechCount = static_cast<long>(value.mechs.size());
    if (!number("PilotCount", pilotCount) || !number("MechCount", mechCount) ||
        pilotCount < 0 || pilotCount > 256 || mechCount < 0 || mechCount > 256) return false;
    if (reading) { value.pilots.resize(pilotCount); value.mechs.resize(mechCount); }
    for (long i = 0; i < pilotCount; ++i) {
        auto& p = value.pilots[i];
        if (!text(std::format("Pilot{}", i).c_str(), p.id) || p.id.empty() ||
            !number(std::format("PilotReady{}", i).c_str(), p.readyDay) || p.readyDay < 0) return false;
    }
    for (long i = 0; i < mechCount; ++i) {
        auto& m = value.mechs[i];
        if (!text(std::format("Mech{}", i).c_str(), m.id) || m.id.empty() ||
            !text(std::format("MechPilot{}", i).c_str(), m.pilot) ||
            !number(std::format("MechReady{}", i).c_str(), m.readyDay) || m.readyDay < 0) return false;
    }
    if (value.day < 0 || value.day > 1000000 || value.nextId < 1 || value.nextId > 1000000 ||
        value.funds < -1000000000 || value.funds > 1000000000 || value.result.fees < 0 || value.result.fees > 100000000 ||
        value.reputation < -1000000 || value.reputation > 1000000 ||
        (phase > 0 && value.company.empty()) || (phase >= 2) != (hasContract != 0) ||
        std::none_of(sector.begin(), sector.end(), [&](auto s) { return value.location == s.id; })) return false;
    if (reading) state = std::move(value);
    return true;
}
}
