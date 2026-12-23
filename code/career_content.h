#pragma once
// GAMEPLAY-18.4 (career B1): which missions a career may offer. Engine-free: code/career_content.cpp gathers the facts (the mounted
// campaign mod, the campaign FIT's mission order, each mission's content digests and owning mod) and this header decides.
// Item 1060 (owner 12-22 10:37): no mod is asked for. A company stands on a Ground (a campaign, and the mod that brings it, if any).
// Logistics C-bills are the only money, so a qualified contract carries no extra payout (the mission's own objective payouts pay
// through LogisticsData::setMissionCompleted); the offer generators add the bonus.
#include "career_state.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career {
// The campaign a company plays on and the mod that serves it ("" = the base game).
struct Ground {
    std::string mod, campaign;
    bool operator==(const Ground&) const = default;
};
// The career's own small campaign (data/campaign/mc2career.fit): an ALL MAPS company belongs to it, so it loads whatever is installed or
// removed later. Its first slot holds the contract's map (LogisticsMissionInfo::setContractMission).
inline constexpr std::string_view homeCampaign = "mc2career";
inline constexpr std::string_view stockCampaign = "campaign";
inline constexpr std::string_view tutorialCampaign = "tutorial";
// The edition the first careers played: the Omnitech "Carver V - Marik Intervention" (CarverVRedux.2) campaign, imported as this mod
// (docs/modding/campaign-import-status.md). Nothing asks for it any more; the ids name old saves and the test fixtures.
inline constexpr std::string_view carverMod = "carver-v-marik-intervention-4d783818";
inline constexpr std::string_view carverCampaign = "carver5redux";
inline constexpr std::string_view campaignEmployer = "Ember Quay Cooperative";            // original fiction (career_state.h sector)
inline constexpr std::string_view campaignObjective = "Complete the main objectives";

// A mission that loads or plays wrong; the reason goes to the log and the career window. mod "" = the base game's own file.
struct KnownBad { std::string_view mod, mission, reason; };
inline constexpr std::array<KnownBad, 0> knownBadMissions{};   // filled by the load proof of every map (slice 2)

// What the engine reports about one mission of the mounted campaign.
struct MissionFacts {
    std::string mission;                          // the campaign FIT's FileName (acb_carver_01)
    std::uint64_t fitDigest = 0, pakDigest = 0;   // mc2::vfs::contentDigest of data/missions/<stem>.fit / .pak; 0 = missing or unreadable
    std::string fitOwner, pakOwner;               // mod id serving each file ("" = stock data or no mod)
    bool authoredUnits = false;                   // the campaign FIT gives this mission PlayLogistics = FALSE
};
// "data\campaign\Carver5Redux.fit" -> "carver5redux": the campaign name a save or the mission list holds as a path.
inline std::string campaignStem(std::string_view path) {
    if (const auto slash = path.find_last_of("/\\"); slash != std::string_view::npos) path.remove_prefix(slash + 1);
    if (const auto dot = path.rfind('.'); dot != std::string_view::npos) path = path.substr(0, dot);
    std::string stem(path);
    std::transform(stem.begin(), stem.end(), stem.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    return stem;
}
// One campaign FIT of the mounted mod and how many missions it lists (0 = it cannot be read).
struct ModCampaign { std::string campaign; std::size_t missions = 0; };
// The ground a NEW company of this order stands on. `activeMod` = the mounted campaign mod, `modCampaigns` = the campaign FITs it brings,
// `chosen` = the campaign the player started or loaded on these layers ("" = none). Many mods bring several (a test campaign beside the real one):
// the chosen one is played, else the one with the most missions; a tutorial only when there is nothing else.
// RANDOM is no choice for a new company of a build with ALL MAPS: it stays on the mounted campaign like CAMPAIGN does.
inline std::expected<Ground, std::string> groundFor(Order order, std::string_view activeMod, std::span<const ModCampaign> modCampaigns,
                                                    std::string_view chosen = {}) {
    if (order == Order::allMaps) return Ground{{}, std::string(homeCampaign)};
    if (activeMod.empty()) return Ground{{}, std::string(stockCampaign)};
    const auto rank = [&](const ModCampaign& c) -> std::size_t {
        if (c.missions == 0 || c.campaign == tutorialCampaign) return c.missions ? 1 : 0;
        return c.campaign == chosen ? static_cast<std::size_t>(-1) : c.missions + 1;
    };
    const ModCampaign* best = nullptr;
    for (const auto& c : modCampaigns)
        if (rank(c) > (best ? rank(*best) : 0)) best = &c;   // equal sizes: the first by name
    if (!best) return std::unexpected("the mounted mod " + std::string(activeMod) + " has no campaign that can be read");
    return Ground{std::string(activeMod), best->campaign};
}

// 64-bit FNV-1a: stable across builds and platforms (std::hash is not), so a fingerprint written by one exe compares in another.
inline std::uint64_t fnv1a(std::uint64_t h, std::string_view bytes) {
    for (const unsigned char c : bytes) { h ^= c; h *= 0x100000001b3ull; }
    return h;
}
inline std::string hex16(std::uint64_t v) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string s(16, '0');
    for (int i = 15; i >= 0; --i, v >>= 4) s[static_cast<std::size_t>(i)] = digits[v & 15];
    return s;
}
// The edition identity of one mission: mod, campaign, mission name and the bytes of its FIT and PAK as the mounted layers serve them.
// Any edit to either file, another campaign or another mod gives another fingerprint, so State::launch refuses a contract frozen on
// an edition that is no longer mounted.
inline std::string fingerprint(std::string_view mod, std::string_view campaign, const MissionFacts& f) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const std::string_view part : {mod, campaign, std::string_view(f.mission)}) { h = fnv1a(h, part); h = fnv1a(h, std::string_view("\0", 1)); }
    h = fnv1a(h, hex16(f.fitDigest));
    h = fnv1a(h, hex16(f.pakDigest));
    return "cv1-" + hex16(h);
}

// One mission's verdict. approved == reason.empty().
struct Qualified {
    MissionSource source;
    std::string reason;
};
inline Qualified qualify(const Ground& ground, std::string_view activeMod, const MissionFacts& f, std::span<const KnownBad> knownBad) {
    Qualified q;
    q.source = {ground.mod, f.mission, "", std::string(campaignEmployer), std::string(campaignObjective), 0, false, "", ground.campaign, f.authoredUnits};
    auto refuse = [&](std::string why) { q.reason = std::move(why); return q; };
    if (activeMod != ground.mod)
        return refuse(ground.mod.empty() ? "a campaign mod is mounted over the base game" : "the mod " + ground.mod + " is not the mounted campaign mod");
    if (ground.campaign.empty()) return refuse("no campaign is running");
    if (f.mission.empty() || !textOk(f.mission)) return refuse("the campaign names no usable mission file");
    if (f.fitDigest == 0) return refuse("data/missions/" + f.mission + ".fit is missing or unreadable");
    if (f.pakDigest == 0) return refuse("data/missions/" + f.mission + ".pak is missing or unreadable");
    // One provider for both files: a FIT of one mod over the PAK of another is a mission nobody made. A mod's campaign may reuse a map of the base game.
    if (f.fitOwner != f.pakOwner || (!f.fitOwner.empty() && f.fitOwner != ground.mod))
        return refuse("the mission files come from another mod (" + (f.fitOwner.empty() ? f.pakOwner : f.fitOwner) + ")");
    for (const auto& bad : knownBad)
        if (bad.mod == f.fitOwner && bad.mission == f.mission) return refuse(std::string(bad.reason));
    q.source.fingerprint = fingerprint(ground.mod, ground.campaign, f);
    q.source.approved = true;
    return q;
}
// Every mission of the campaign, in the campaign FIT's order (duplicates dropped, first wins).
inline std::vector<Qualified> qualifyAll(const Ground& ground, std::string_view activeMod, std::span<const MissionFacts> missions,
                                         std::span<const KnownBad> knownBad) {
    std::vector<Qualified> out;
    for (const auto& f : missions) {
        if (std::any_of(out.begin(), out.end(), [&](const Qualified& q) { return q.source.mission == f.mission; })) continue;
        out.push_back(qualify(ground, activeMod, f, knownBad));
    }
    return out;
}
// The approved sources only, in order: what CatalogGenerator may offer.
inline std::vector<MissionSource> approvedSources(std::span<const Qualified> verdicts) {
    std::vector<MissionSource> out;
    for (const auto& q : verdicts) if (q.source.approved && q.reason.empty()) out.push_back(q.source);
    return out;
}

// Engine glue (code/career_content.cpp; not linked into the engine-free unit tests).
struct CampaignMission { std::string mission; bool authoredUnits = false; };   // authoredUnits: PlayLogistics = FALSE
std::vector<CampaignMission> campaignMissionOrder(std::string_view campaign);  // [GroupN MissionM] in group order
MissionFacts missionFacts(std::string_view mission);                        // digests + owners through the mounted VFS layers
std::expected<Ground, std::string> mountedGround(Order order, std::string_view chosen = {});   // groundFor() with what is mounted now
std::vector<Qualified> qualifyMounted(const Ground& ground);                // the ground's campaign as mounted now; logs [CAREER v1] event=qualify
Qualified qualifyMountedMission(const Ground& ground, std::string_view mission);   // one mission, fresh (launch compares against this)
}
