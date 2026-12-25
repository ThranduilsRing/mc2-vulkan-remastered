// code/campaign_economy.h -- pure rules for the campaign-economy features of the Magic builds (MCO, MC2X) and the extra briefing text
// of MCO missions. Standard library only.
//
// What the originals did (read from MCORel.exe / MC2XGame.exe, version.txt, the mc2x strings table; Magic's exes are the only source):
//   * Unspent Resource Points convert to C-Bills 1:1 when the mission ends ("UNSPENT RESOURCE POINTS %ld CONVERTED TO %ld CBills",
//     MCO 0.093, MC2X option AutoCBills).
//   * MC2X also has two in-mission buttons: "Down to Resource Points" (10000 C-Bills, or all of them when fewer) and "Up to CBills"
//     (every RP). Both 1:1 in the original; the owner asked for a steep penalty on buying RP, so buying costs kCbillsPerBoughtRp.
//   * MCO charges pilot salaries and mech maintenance after each mission (version.txt 0.342) and has a Pilot Hire screen. The salary
//     and maintenance formulas live in the exe as float sums the data files do not name: the numbers below are this port's
//     reconstruction (maintenance = 1% of the mech's price, as the exe's 0.01 factor over the mech price sum; salary from the skills).
//   * MCO missions carry Blurb3 (story continuation), Blurb4 ("tactical information") and Blurb5 (story) next to stock's Blurb/Blurb2.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::economy {

inline std::string_view pilotDisplayName(std::string_view localized, std::string_view authored,
                                        std::string_view callsign, std::string_view fileStem) {
    for (const auto candidate : {localized, authored, callsign})
        if (candidate.find_first_not_of(" \t\r\n") != std::string_view::npos)
            return candidate;
    return fileStem;
}

// Which features a campaign switches on. A campaign declares them by being (or depending on) the MCO / MC2X compat base.
struct Profile {
    bool rpExchange   = false;  // RP -> C-Bills at mission end, C-Bills -> RP on request (MCO and MC2X)
    bool pilotFees    = false;  // salaries and maintenance charged after each mission (MCO)
    bool pilotHiring  = false;  // the Pilot Hire list (MCO)
    bool operator==(const Profile&) const = default;
    bool any() const { return rpExchange || pilotFees || pilotHiring; }
};

namespace detail {
inline bool ieq(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}
inline bool istarts(std::string_view a, std::string_view prefix) { return a.size() >= prefix.size() && ieq(a.substr(0, prefix.size()), prefix); }
}  // namespace detail

// activeMod: the played campaign's mod folder id (empty = the stock campaign); dependencies: that mod.json's "dependencies" ids.
// The stock campaign never gets a profile, even with the MCO/MC2X mechs add-on selected: that add-on only adds content.
inline Profile profileFor(std::string_view activeMod, const std::vector<std::string>& dependencies) {
    if (activeMod.empty()) return {};
    bool mco = detail::istarts(activeMod, "mco"), mc2x = detail::istarts(activeMod, "mc2x");
    for (const auto& dep : dependencies) {
        mco = mco || detail::ieq(dep, "mco-compat");
        mc2x = mc2x || detail::ieq(dep, "mc2x-compat");
    }
    Profile p;
    if (mco) p = {true, true, true};
    else if (mc2x) p.rpExchange = true;
    return p;
}

// Resource Points <-> C-Bills.
inline constexpr std::int64_t kCbillsPerRetiredRp = 1;   // each unspent RP is worth this many C-Bills at mission end (and for "Up to CBills")
inline constexpr std::int64_t kCbillsPerBoughtRp  = 4;   // each RP bought with C-Bills costs this many (the steep penalty)
inline constexpr std::int64_t kBuyChunkCbills     = 10000;  // the original "Down to Resource Points" button spends this much per press

inline std::int64_t cbillsForRp(std::int64_t rp) { return rp > 0 ? rp * kCbillsPerRetiredRp : 0; }
// The C-Bills a mission's unspent RP turn into at a win; 0 for a campaign without the rule. The results screen and the settlement share it.
inline std::int64_t rpPayout(const Profile& p, std::int64_t unspentRp) { return p.rpExchange ? cbillsForRp(unspentRp) : 0; }
// The results screen's own line for that payout, in the overlay's two columns: the label and the right-aligned figure.
inline std::string rpResultsLabel(std::int64_t unspentRp) { return "RESOURCE POINTS: " + std::to_string(unspentRp) + " ->"; }
inline std::string rpResultsAmount(std::int64_t cbills) { return "+" + std::to_string(cbills); }
// RP a stake of C-Bills buys; whole RP only, the remainder stays with the player.
inline std::int64_t rpForCbills(std::int64_t cbills) { return cbills > 0 ? cbills / kCbillsPerBoughtRp : 0; }
inline std::int64_t costOfRp(std::int64_t rp) { return rp > 0 ? rp * kCbillsPerBoughtRp : 0; }
// One press of "buy RP": a chunk, or everything the player has when that is less. Returns the C-Bills spent; rpBought gets what they bought.
inline std::int64_t buyChunk(std::int64_t cbillsAvailable, std::int64_t& rpBought) {
    const std::int64_t stake = std::min(cbillsAvailable > 0 ? cbillsAvailable : 0, kBuyChunkCbills);
    rpBought = rpForCbills(stake);
    return costOfRp(rpBought);
}

// Fees. Whole C-Bills, rounded to nearest (halves up); never negative.
inline std::int64_t mechMaintenance(std::int64_t mechPrice) { return mechPrice > 0 ? (mechPrice + 50) / 100 : 0; }
inline std::int64_t pilotSalary(float gunnery, float piloting) {
    const double skill = std::clamp(gunnery, 0.f, 1e6f) + std::clamp(piloting, 0.f, 1e6f);
    return static_cast<std::int64_t>(skill * 20.0 + 0.5);
}
inline std::int64_t hireCost(std::int64_t salary) { return salary > 0 ? salary * 10 : 0; }   // a one-time fee, ten missions of pay

// In-mission RP exchange, held out of the campaign balance until the mission is WON. Selling/buying RP moves this ledger and the RP
// pool only; abort, loss and retry discard it (the mission restores its RP), so the exchange can never be repeated for money.
struct RpLedger {
    std::int64_t pending = 0;   // C-Bills gained (+) or spent (-) by the exchange this mission
    std::int64_t effective(std::int64_t campaignCbills) const { return campaignCbills + pending; }
    std::int64_t sell(std::int64_t rp) { const std::int64_t g = cbillsForRp(rp); pending += g; return g; }
    // One buy press against the visible balance; returns the C-Bills spent, rpBought gets the RP.
    std::int64_t buy(std::int64_t campaignCbills, std::int64_t& rpBought) { const std::int64_t s = buyChunk(effective(campaignCbills), rpBought); pending -= s; return s; }
    std::int64_t commit() { const std::int64_t p = pending; pending = 0; return p; }   // win: fold into the campaign balance
    void discard() { pending = 0; }                                                     // abort / loss / retry
    // The in-mission save keeps the ledger beside the RP it moved, so a load restores both halves of the exchange. F is a FitIniFile.
    // The FIT long is 32 bits on Windows: RpLedgerPending keeps the low 32 bits (all of a value that fits, as older saves wrote it) and
    // RpLedgerPendingHigh, written only when the value does not fit, the high 32 bits, so no pending value is ever narrowed.
    template <class F> void save(F& f) const {
        if (!pending) return;
        f.writeIdLong("RpLedgerPending", static_cast<long>(static_cast<std::int32_t>(pending)));
        if (pending != static_cast<std::int32_t>(pending)) f.writeIdLong("RpLedgerPendingHigh", static_cast<long>(static_cast<std::int32_t>(pending >> 32)));
    }
    template <class F> void load(F& f) {   // absent (older save) = 0
        long low = 0, high = 0;
        f.readIdLong("RpLedgerPending", low);
        if (f.readIdLong("RpLedgerPendingHigh", high) != 0) { pending = static_cast<std::int32_t>(low); return; }
        pending = static_cast<std::int64_t>(static_cast<std::uint64_t>(static_cast<std::uint32_t>(high)) << 32 | static_cast<std::uint32_t>(low));
    }
};

// C-Bills a script-held mission's addmoney gives, held until the mission is WON (a container in MC1). Saved only by an in-mission save.
struct ScriptMoney {
    static constexpr long Max = 100'000'000;
    long held = 0;
    void add(long amount) { held = static_cast<long>(std::clamp<long long>(static_cast<long long>(held) + amount, 0, Max)); }
    long take() { const long h = held; held = 0; return h; }   // win: pay once
    template <class F> void save(F& f) const { if (held) f.writeIdLong("ScriptMoney", held); }
    template <class F> void load(F& f) { held = 0; if (f.readIdLong("ScriptMoney", held) != 0 || held < 0 || held > Max) held = 0; }
};

// What the end of a mission settles: the balance after fees, what was charged, and what could not be paid.
struct Settlement {
    std::int64_t salaries = 0, maintenance = 0, rpConverted = 0, rpCbills = 0;
    std::int64_t balance = 0;      // C-Bills after the settlement; never below zero
    std::int64_t unpaid = 0;       // fees that exceeded the money (the debt is forgiven; the player starts the next mission at zero)
};
inline Settlement settleMission(const Profile& p, std::int64_t cbills, std::int64_t unspentRp, std::int64_t salaries, std::int64_t maintenance) {
    Settlement s;
    s.balance = cbills;
    if (const std::int64_t cbills = rpPayout(p, unspentRp); cbills > 0) { s.rpConverted = unspentRp; s.rpCbills = cbills; s.balance += cbills; }
    if (p.pilotFees) {
        s.salaries = std::max<std::int64_t>(0, salaries);
        s.maintenance = std::max<std::int64_t>(0, maintenance);
        const std::int64_t fees = s.salaries + s.maintenance;
        s.unpaid = std::max<std::int64_t>(0, fees - s.balance);
        s.balance = std::max<std::int64_t>(0, s.balance - fees);
    }
    return s;
}

// The extra briefing text of an MCO mission (its .fit [MissionSettings] Blurb3/4/5). Empty tabs are not offered.
struct BriefingTabs {
    std::string story;      // Blurb3 (the journal's next entry) then Blurb5 (the background)
    std::string tactical;   // Blurb4
    bool hasStory() const { return !story.empty(); }
    bool hasTactical() const { return !tactical.empty(); }
    bool any() const { return hasStory() || hasTactical(); }
};
inline std::string trimBlurb(std::string_view text) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && blank(text.front())) text.remove_prefix(1);
    while (!text.empty() && blank(text.back())) text.remove_suffix(1);
    std::string out;
    for (const char c : text) if (c != '\r') out.push_back(c);
    return out;
}
inline BriefingTabs briefingTabs(std::string_view blurb3, std::string_view blurb4, std::string_view blurb5) {
    BriefingTabs t;
    const std::string cont = trimBlurb(blurb3), background = trimBlurb(blurb5);
    t.story = cont.empty() ? background : background.empty() ? cont : cont + "\n\n" + background;
    t.tactical = trimBlurb(blurb4);
    return t;
}

}  // namespace mc2::economy
