#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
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
inline std::optional<System> findSector(std::string_view id) {
    for (const auto& s : sector) if (id == s.id) return s;
    return std::nullopt;
}
template<class Set, class Key> bool addUnique(Set& set, const Key& key) {   // true when the key was not there yet
    if (set.contains(key)) return false;
    set.insert(key);
    return true;
}
// The save format's own limits (one place, used by the mutators and by validate()).
inline constexpr std::size_t maxText = 512;      // a saved string is shorter than this
inline constexpr long maxRoster = 256, maxDay = 1000000, maxId = 1000000, maxSeed = 2000000000;
inline constexpr long maxMoney = 1000000000, maxFee = 100000000, maxDays = 365, maxReputation = 1000000;
// A saved string must round-trip through the FIT string grammar: printable, no quote, no line break.
inline bool textOk(std::string_view s) {
    return s.size() < maxText && std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f || c == '"'; });
}
struct Pilot { std::string id; long readyDay = 0; };
struct Mech { std::string id, pilot; long readyDay = 0; };
struct MissionSource {
    std::string mod, mission, fingerprint, employer, objective;
    long payout = 0;
    bool approved = false;
    std::string title, campaign;   // v3: the name shown to the player ("" = use `mission`) and the campaign the fingerprint was made for
    bool authoredUnits = false;    // not saved: the campaign starts this mission with its own units (PlayLogistics = FALSE), so it needs no owned mech
};
inline bool sourceTextOk(const MissionSource& s) {
    return textOk(s.mod) && textOk(s.mission) && textOk(s.fingerprint) && textOk(s.employer) && textOk(s.objective) && textOk(s.title) && textOk(s.campaign);
}
// level and light (v3) are reserved for the difficulty level and day/night of a contract: always 0 until a build uses them.
struct Contract { long id = 0; MissionSource source; long days = 1; long level = 0, light = 0; };
struct Result { bool won = false; long fees = 0; };
// GAMEPLAY-18.9 (career C, [Career] v2): how contracts are offered. campaign = the mounted campaign in its own order (career B);
// random = any qualified Carver V mission the company has not won yet (GAMEPLAY-18.12; only companies that already have it);
// allMaps (v3, the default of a new company) = every map that can be won alone: the base game's with the own company, an installed pack's with
// a lance of the employer (career_trip.h).
enum class Order : long { campaign, random, allMaps };
// Carver V's opening mission has PlayLogistics = FALSE: it quickstarts its authored units instead of the owned force group, so a random
// board never offers it, a random contract naming it is never accepted, and a restored one never launches (launchRefusal).
inline constexpr std::string_view openingMission = "acb_carver_01";
inline bool randomExcludes(Order order, std::string_view mission) { return order == Order::random && mission == openingMission; }
inline constexpr long maxCompleted = 256;   // a longer list drops its oldest win, but never a story's (career_story.h)
// A won mission of a story (campaign as career) is remembered under its own key, so an ordinary contract on the same map never counts for it.
inline constexpr std::string_view storyKeyPrefix = "story:";
inline std::string storyKey(std::string_view story, std::string_view mission) { return std::string(storyKeyPrefix) + std::string(story) + "/" + std::string(mission); }
inline bool isStoryKey(std::string_view key) { return key.starts_with(storyKeyPrefix); }
// The key a won mission is remembered under. ALL MAPS needs the pack in it (packs share mission names); the campaign orders keep the bare
// name of version 2, which their boards compare with.
inline std::string completedKey(Order order, std::string_view mod, std::string_view mission) {
    return order == Order::allMaps && !mod.empty() ? std::string(mod) + "/" + std::string(mission) : std::string(mission);
}
// A win is kept once. A full list makes room by dropping its oldest key that is not a story's; a list of story keys only has no room and
// stays as it is (false): no story completion is ever deleted by a later win.
inline bool rememberWin(std::vector<std::string>& won, const std::string& key) {
    if (std::find(won.begin(), won.end(), key) != won.end()) return true;
    if (std::ssize(won) >= maxCompleted) {
        const auto plain = std::find_if(won.begin(), won.end(), [](const std::string& k) { return !isStoryKey(k); });
        if (plain == won.end()) return false;
        won.erase(plain);
    }
    won.push_back(key);
    return true;
}
// The company's own save-file name (v3), without folder and extension: a fixed start, then plain characters only, so a damaged or edited
// save can never name a path. No capitals: the save is written through FullPathFileName, which lower-cases, so on a case-sensitive disk
// any other name would never be found again and the next company would overwrite the file. career_home.h makes one.
inline constexpr std::string_view saveNamePrefix = "career_";
inline constexpr std::size_t maxSaveName = 64;
inline bool saveNameChar(unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '_' || c == '-'; }
inline bool saveNameOk(std::string_view s) {
    return s.size() > saveNamePrefix.size() && s.size() <= maxSaveName && s.starts_with(saveNamePrefix) && std::all_of(s.begin(), s.end(), saveNameChar);
}
// GAMEPLAY-18.12: a random-order company's board seed, from its name (FNV-1a): the same company sees the same boards on every PC.
inline long seedFor(std::string_view company) {
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : company) { h ^= c; h *= 1099511628211ull; }
    return static_cast<long>(h % 2000000000ull);
}
struct State {
    Phase phase = Phase::inactive;
    std::string company, location = sector[0].id;
    long funds = 0, reputation = 0, day = 0, seed = 1, nextId = 1;
    std::vector<Pilot> pilots;
    std::vector<Mech> mechs;
    std::optional<Contract> contract;
    Result result;
    Order order = Order::campaign;            // v2
    std::vector<std::string> completed;       // v2: missions this company has won (completedKey), in the order it won them
    std::string saveName;                     // v3: the file every hub save goes to; "" = not picked yet (a company from an older save)

    bool active() const { return phase != Phase::inactive; }
    // Starts a fresh company: nothing from an earlier state leaks into it.
    bool start(std::string name, long balance, Order mode = Order::campaign) {
        if (phase != Phase::inactive || name.empty() || !textOk(name) || balance < 0 || balance > maxMoney) return false;
        *this = State{};
        company = std::move(name); funds = balance; order = mode; phase = Phase::board;
        if (mode != Order::campaign) seed = seedFor(company);   // campaign order keeps the default seed
        return true;
    }
    // Only a qualified (approved, fingerprinted) mission can be frozen into a contract.
    bool accept(const Contract& offer) {
        if (randomExcludes(order, offer.source.mission)) return false;
        if ((phase != Phase::board && phase != Phase::settled) || offer.id != nextId ||
            nextId >= maxId || offer.source.mission.empty() || offer.source.fingerprint.empty() || !offer.source.approved ||
            !sourceTextOk(offer.source) || offer.source.payout < 0 || offer.source.payout > maxFee ||
            offer.days < 1 || offer.days > maxDays)
            return false;
        contract = offer; ++nextId; result = {}; phase = Phase::ready;
        return true;
    }
    // A frozen contract can be dropped until it deploys: back to the board it was picked from (same id, so the same board is offered).
    bool cancel() {
        if (phase != Phase::ready || !contract || nextId < 2) return false;
        contract.reset(); --nextId; result = {}; phase = Phase::board;
        return true;
    }
    // A deployed contract whose mission never came to an end (the player is back at the menu, or its map is gone) is ready again.
    bool recall() {
        if (phase != Phase::deployed || !contract) return false;
        phase = Phase::ready;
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
            outcome.fees < 0 || outcome.fees > maxFee) return false;
        result = outcome; phase = Phase::debrief;
        return true;
    }
    // What the contract itself pays at settlement: its payout when won, less its fees. The campaign's own mission pay is NOT in it
    // (setMissionCompleted already paid that into the logistics C-bills).
    long settlementDelta() const {
        if (!contract) return 0;
        return (result.won ? contract->source.payout : 0) - result.fees;
    }
    // The same against the company's balance: in ALL MAPS the fees never take it below zero.
    long settlementDelta(long ledgerFunds) const {
        const long delta = settlementDelta();
        return order == Order::allMaps ? std::max(delta, -std::max(ledgerFunds, 0L)) : delta;
    }
    // One money source (owner pick 12-17 11:34, GAMEPLAY-18.1 B decision 1): the logistics C-bills. The caller pays settlementDelta()
    // into that ledger ONCE and passes the ledger balance after it; settle only mirrors that balance, so nothing is ever paid twice.
    bool settle(long id, long ledgerFunds) {
        if (phase != Phase::debrief || !contract || contract->id != id) return false;
        const long rep = reputation + (result.won ? 1 : -1);
        if (ledgerFunds < -maxMoney || ledgerFunds > maxMoney || day > maxDay - contract->days || rep < -maxReputation || rep > maxReputation) return false;
        if (result.won) {
            const std::string key = completedKey(order, contract->source.mod, contract->source.mission);
            rememberWin(completed, key);
        }
        funds = ledgerFunds; day += contract->days;
        reputation = rep; phase = Phase::settled;
        return true;
    }
};
// Every invariant the save format relies on, checked on a plain value BEFORE a byte is written and again after a read.
inline bool valid(const State& s) {
    const long phase = static_cast<long>(s.phase);
    if (phase < 0 || phase > 5 || !textOk(s.company) || (phase > 0 && s.company.empty()) || !findSector(s.location) ||
        s.funds < -maxMoney || s.funds > maxMoney || s.reputation < -maxReputation || s.reputation > maxReputation ||
        s.day < 0 || s.day > maxDay || s.seed < 0 || s.seed > maxSeed || s.nextId < 1 || s.nextId > maxId ||
        s.result.fees < 0 || s.result.fees > maxFee || (phase >= 2) != s.contract.has_value()) return false;
    if (s.contract) {
        const auto& c = *s.contract;
        if (c.id < 1 || c.id != s.nextId - 1 || c.days < 1 || c.days > maxDays || c.source.payout < 0 || c.source.payout > maxFee ||
            c.source.mission.empty() || c.source.fingerprint.empty() || !sourceTextOk(c.source) || c.level != 0 || c.light != 0) return false;
    }
    if (std::ssize(s.pilots) > maxRoster || std::ssize(s.mechs) > maxRoster) return false;
    const long order = static_cast<long>(s.order);
    if (order < 0 || order > static_cast<long>(Order::allMaps) || std::ssize(s.completed) > maxCompleted) return false;
    if (!s.saveName.empty() && !saveNameOk(s.saveName)) return false;
    std::set<std::string_view> won;
    for (const auto& m : s.completed)
        if (m.empty() || !textOk(m) || !addUnique(won, std::string_view(m))) return false;
    std::set<std::string_view> pilotIds, mechIds, assigned;
    for (const auto& p : s.pilots)
        if (p.id.empty() || !textOk(p.id) || p.readyDay < 0 || p.readyDay > maxDay || !addUnique(pilotIds, std::string_view(p.id))) return false;
    for (const auto& m : s.mechs) {
        if (m.id.empty() || !textOk(m.id) || !textOk(m.pilot) || m.readyDay < 0 || m.readyDay > maxDay || !addUnique(mechIds, std::string_view(m.id))) return false;
        if (!m.pilot.empty() && (!pilotIds.contains(m.pilot) || !addUnique(assigned, std::string_view(m.pilot)))) return false;
    }
    return true;
}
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
