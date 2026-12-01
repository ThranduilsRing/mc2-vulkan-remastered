#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace mc2::career {
// big62-career.md, P1: prove B's persistent company/settlement before A's map.
enum class Phase : long { inactive, board, ready, deployed, debrief, settled };
struct System { const char* id; const char* name; const char* description; };
// Original fiction only; no canonical 3025/3039 or MekHQ/mm-data content.
inline constexpr std::array<System, 4> sector{{
    {"ember_quay", "Ember Quay", "A repair port above a copper desert."},
    {"glassmere", "Glassmere", "Reservoir settlements under mirrored ridges."},
    {"quiet_anvil", "Quiet Anvil", "An independent foundry cooperative."},
    {"reedfall", "Reedfall", "Marsh farms and a weather station."}
}};
struct Pilot { std::string id; long readyDay = 0; };
struct Mech { std::string id, pilot; long readyDay = 0; };
struct MissionSource {
    std::string mod, mission, fingerprint, employer, objective;
    long payout = 0;
    bool approved = false;
};
struct Contract { long id = 0; MissionSource source; long days = 1; };
struct Result { bool won = false; long fees = 0; };
struct State {
    Phase phase = Phase::inactive;
    std::string company, location = sector[0].id;
    long funds = 0, reputation = 0, day = 0, seed = 1, nextId = 1;
    std::vector<Pilot> pilots;
    std::vector<Mech> mechs;
    std::optional<Contract> contract;
    Result result;

    bool start(std::string name, long balance) {
        if (phase != Phase::inactive || name.empty() || name.size() >= 512 || balance < 0 || balance > 1000000000) return false;
        company = std::move(name); funds = balance; phase = Phase::board;
        return true;
    }
    bool accept(const Contract& offer) {
        if ((phase != Phase::board && phase != Phase::settled) || offer.id != nextId ||
            nextId >= 1000000 || offer.source.mission.empty() || offer.source.fingerprint.empty() ||
            offer.source.payout < 0 || offer.source.payout > 100000000 || offer.days < 1 || offer.days > 365)
            return false;
        contract = offer; ++nextId; result = {}; phase = Phase::ready;
        return true;
    }
    bool launch(const MissionSource& mounted) {
        if (phase != Phase::ready || !contract || !mounted.approved ||
            !contract->source.approved || mounted.mod != contract->source.mod ||
            mounted.mission != contract->source.mission || mounted.fingerprint != contract->source.fingerprint)
            return false;
        phase = Phase::deployed;
        return true;
    }
    bool finish(long id, Result outcome) {
        if (phase != Phase::deployed || !contract || contract->id != id ||
            outcome.fees < 0 || outcome.fees > 100000000) return false;
        result = outcome; phase = Phase::debrief;
        return true;
    }
    bool settle(long id) {
        if (phase != Phase::debrief || !contract || contract->id != id) return false;
        const std::int64_t balance = std::int64_t(funds) + (result.won ? contract->source.payout : 0) - result.fees;
        if (balance < -1000000000 || balance > 1000000000 || day > 1000000 - contract->days) return false;
        funds = static_cast<long>(balance); day += contract->days;
        reputation += result.won ? 1 : -1; phase = Phase::settled;
        return true;
    }
};
class ContractGenerator {
public:
    virtual ~ContractGenerator() = default;
    virtual std::vector<Contract> offers(const State&) const = 0;
};
// Sources are qualified native mission FIT/PAK pairs, never synthetic story rewrites.
class CatalogGenerator final : public ContractGenerator {
    std::span<const MissionSource> sources;
public:
    explicit CatalogGenerator(std::span<const MissionSource> catalog) : sources(catalog) {}
    std::vector<Contract> offers(const State& state) const override {
        if (state.phase != Phase::board && state.phase != Phase::settled) return {};
        std::vector<Contract> board;
        for (const auto& source : sources)
            if (source.approved && !source.fingerprint.empty()) board.push_back({state.nextId, source, 1});
        if (!board.empty()) {
            const auto offset = (std::uint64_t(state.seed) + state.nextId - 1) % board.size();
            std::rotate(board.begin(), board.begin() + offset, board.end());
        }
        return board;
    }
};
// TODO(big62 P0/P1): qualify local content hashes/dependencies and bridge the
// logistics roster, mission launch and debrief. This descriptor is NOT approved.
inline const MissionSource reduxPreview{
    "carver-v-marik-intervention-4d783818", "acb_carver_01", "",
    "Ember Quay Cooperative", "Complete the authored mission objectives", 25000, false};
}
