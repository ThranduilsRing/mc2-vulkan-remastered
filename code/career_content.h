#pragma once
// GAMEPLAY-18.4 (career B1): which missions a career may offer. Engine-free: code/career_content.cpp gathers the facts (the mounted
// campaign mod, the campaign FIT's mission order, each mission's content digests and owning mod) and this header decides.
// Owner pick 12-17 11:34 (GAMEPLAY-18.1 = B): Carver V mod content only; logistics C-bills are the only money, so a qualified contract
// carries no extra payout (the mission's own objective payouts pay through LogisticsData::setMissionCompleted).
#include "career_state.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career {
// The one edition a B career plays: the Omnitech "Carver V - Marik Intervention" (CarverVRedux.2) campaign, imported as this mod
// (docs/modding/campaign-import-status.md). Its bytes are user-supplied and never shipped; only the ids below are named here.
inline constexpr std::string_view carverMod = "carver-v-marik-intervention-4d783818";
inline constexpr std::string_view carverCampaign = "carver5redux";
inline constexpr std::string_view carverEmployer = "Ember Quay Cooperative";            // original fiction (career_state.h sector)
inline constexpr std::string_view carverObjective = "Complete the authored mission objectives";

// A mission whose headless probe load failed on the qualifying lane (GAMEPLAY-18.4 proof); the reason is shown in the career window.
struct KnownBad { std::string_view mission, reason; };
inline constexpr std::array<KnownBad, 0> carverKnownBad{};   // filled from the B1 probe receipts; pending lane probe; no failures recorded yet

// What the engine reports about one mission of the mounted campaign.
struct MissionFacts {
    std::string mission;                          // the campaign FIT's FileName (acb_carver_01)
    std::uint64_t fitDigest = 0, pakDigest = 0;   // mc2::vfs::contentDigest of data/missions/<stem>.fit / .pak; 0 = missing or unreadable
    std::string fitOwner, pakOwner;               // mod id serving each file ("" = stock data or no mod)
};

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
inline Qualified qualify(std::string_view activeMod, std::string_view campaign, const MissionFacts& f, std::span<const KnownBad> knownBad) {
    Qualified q;
    q.source = {std::string(carverMod), f.mission, "", std::string(carverEmployer), std::string(carverObjective), 0, false};
    auto refuse = [&](std::string why) { q.reason = std::move(why); return q; };
    if (activeMod != carverMod) return refuse("the mounted campaign mod is not Carver V - Marik Intervention");
    if (campaign != carverCampaign) return refuse("not the Carver V campaign");
    if (f.mission.empty() || !textOk(f.mission)) return refuse("the campaign names no usable mission file");
    if (f.fitDigest == 0) return refuse("data/missions/" + f.mission + ".fit is missing or unreadable");
    if (f.pakDigest == 0) return refuse("data/missions/" + f.mission + ".pak is missing or unreadable");
    if (f.fitOwner != carverMod || f.pakOwner != carverMod) return refuse("the mission files are not served by the Carver V mod");
    for (const auto& bad : knownBad)
        if (bad.mission == f.mission) return refuse(std::string(bad.reason));
    q.source.fingerprint = fingerprint(activeMod, campaign, f);
    q.source.approved = true;
    return q;
}
// Every mission of the campaign, in the campaign FIT's order (duplicates dropped, first wins).
inline std::vector<Qualified> qualifyAll(std::string_view activeMod, std::string_view campaign, std::span<const MissionFacts> missions,
                                         std::span<const KnownBad> knownBad) {
    std::vector<Qualified> out;
    for (const auto& f : missions) {
        if (std::any_of(out.begin(), out.end(), [&](const Qualified& q) { return q.source.mission == f.mission; })) continue;
        out.push_back(qualify(activeMod, campaign, f, knownBad));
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
std::vector<std::string> campaignMissionOrder(std::string_view campaign);   // [GroupN MissionM] FileName in group order
MissionFacts missionFacts(std::string_view mission);                        // digests + owners through the mounted VFS layers
std::vector<Qualified> qualifyMounted();                                    // the Carver V campaign as mounted now; logs [CAREER v1] event=qualify
Qualified qualifyMountedMission(std::string_view mission);                  // one mission, fresh (launch compares against this)
}
