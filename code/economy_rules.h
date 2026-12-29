// code/economy_rules.h -- pure helpers for the two economy rules (GameRules::cbillMultiplier, GameRules::salvage). Standard library only.
//
// payoutScaled: the mission-objective C-Bill payout (LogisticsData::endMission, per successful objective) scaled by the multiplier percent.
//   pct == 100 returns the input untouched; otherwise a 64-bit intermediate, truncation toward zero, clamped to int. Only the objective
//   payout is scaled: the additionalCBills stipend, salvage refunds and cheats are not income from objectives and stay unscaled.
// salvagePriceFactor: the fraction of a mech's cost charged to salvage it (salvagemecharea.cpp). MC2 (stock) is exactly 0.8f; Generous is
//   0.6f (cheaper); Scarce is 1.0f (full price). No RNG; which mechs are offered for salvage is unchanged.
#pragma once

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "game_rules.h"

namespace mc2::rules {

inline long weaponSupplyCap(long mode) { return mode == 1 ? 2 : mode == 2 ? 1 : mode == 3 ? 3 : 0; }
// With PurchaseVehicles ON the vehicle bay is live, so a salvaged vehicle joins the deployable inventory; with it OFF it goes to the stockpile.
inline bool salvagedVehicleDeployable(bool purchaseVehicles) { return purchaseVehicles; }
// Post-mission salvage list: only a ticked row is received. A mech joins the mech bay; a vehicle the deployable inventory or the stockpile.
enum class SalvageReceipt { None, Inventory, Stockpile };
inline SalvageReceipt salvageRowReceipt(bool ticked, bool vehicleUnit, bool purchaseVehicles) {
    if (!ticked) return SalvageReceipt::None;
    return !vehicleUnit || salvagedVehicleDeployable(purchaseVehicles) ? SalvageReceipt::Inventory : SalvageReceipt::Stockpile;
}
// The shown and charged salvage price. A vehicle the player cannot deploy (PurchaseVehicles off: it goes to the stockpile) costs nothing.
inline long salvageRowPrice(bool vehicleUnit, bool purchaseVehicles, long price) {
    return vehicleUnit && !salvagedVehicleDeployable(purchaseVehicles) ? 0 : price;
}
// Foot infantry (infantry, powered armor, elementals), read from the unit's own data, never from a name list: at most 5 t, and a mech
// chassis (MC2X/MCO elementals), a vehicle off the sensor list (IsSensorContact=FALSE) or a vehicle without a crew (PathLocks=FALSE) of
// at most 2 t. Neither mark alone: the 70 t IceRunner has no sensor contact, the stock Jeep, ArmoredCar and Forklift no path locks.
inline bool footInfantry(float tons, bool vehicle, bool sensorContact, bool pathLocks) {
    return tons <= 5.f && (!vehicle || !sensorContact || (!pathLocks && tons <= 2.f));
}
// A campaign whose own purchase files sell a foot unit keeps it everywhere; elsewhere foot infantry is never listed, stocked or deployed.
inline bool footHidden(bool foot, bool campaignSells) { return foot && !campaignSells; }
// The vehicle stockpile: salvaged ground vehicles and infantry held by variant name. It is not the mech bay (no pilots, no loadout, never
// deployed as a mech); it persists in the campaign save and is shown on the salvage screen.
struct VehicleStockpile {
    std::map<std::string, long> held;
    void add(std::string_view name, long n = 1) { if (!name.empty() && n > 0) held[std::string(name)] += n; }
    long total() const { long t = 0; for (const auto& [name, n] : held) t += n; return t; }
    // One unit leaves the stockpile (a career sale, GAMEPLAY-18.15); a kind with none left is dropped. false when none is held.
    bool take(std::string_view name) {
        const auto it = held.find(std::string(name));
        if (it == held.end()) return false;
        auto& [kind, count] = *it;
        if (count <= 0) return false;
        if (--count == 0) held.erase(it);
        return true;
    }
};
// A campaign save written before the stockpile (no VehicleStockpile block) holds its salvaged vehicles in the mech inventory. On load those
// move to the stockpile: any inventory vehicle outside the force group. Not when the rules let the player buy vehicles (a bought one is
// indistinguishable from a salvaged one there), and never for a save that already has the block.
inline bool migrateVehicleToStockpile(bool stockpileBlockPresent, bool vehicleUnit, bool inForceGroup, bool purchaseVehicles) {
    return !stockpileBlockPresent && vehicleUnit && !inForceGroup && !purchaseVehicles;
}
inline bool salvageVehicleEligible(bool all, bool vehicles, bool enemy, bool air, bool disabled, bool destroyed) {
    return all && vehicles && enemy && !air && (disabled || destroyed);
}
// One answer for the count that opens the salvage screen and for its vehicle rows: an eligible wreck with a catalog variant that is
// not hidden foot infantry.
inline bool salvageVehicleRow(bool eligible, bool hasVariant, bool hiddenFoot) { return eligible && hasVariant && !hiddenFoot; }
// The salvage screen opens when the campaign mission asks for it (PlaySalvage) or when it has at least one vehicle row to offer.
// One answer, computed once, gates both the screen and the pilot-review sequencing.
inline bool showSalvageScreen(bool playSalvage, long vehicleRows) {
    return playSalvage || vehicleRows > 0;
}

// Ticking either kind of row debits its shown price; unticking refunds it. Under infinite money no row moves C-Bills.
inline long salvageRowBalanceDelta(bool infiniteMoney, bool pressedNow, long cost) {
    if (infiniteMoney) return 0;
    return pressedNow ? -cost : cost;
}
// ALL THAT FITS: choosable rows from the top of the list while the money reaches; the first row it cannot pay stops the run.
// Rows that cannot be chosen (unknown variant) are skipped. Infinite money takes every choosable row.
inline std::vector<bool> salvageAllThatFits(const std::vector<long>& prices, const std::vector<bool>& selectable, long money, bool infiniteMoney) {
    std::vector<bool> chosen(prices.size(), false);
    long left = money;
    for (std::size_t i = 0; i < prices.size(); ++i) {
        if (i >= selectable.size() || !selectable[i]) continue;
        const long price = std::max(0L, prices[i]);
        if (!infiniteMoney && price > left) break;
        chosen[i] = true;
        if (!infiniteMoney) left -= price;
    }
    return chosen;
}
// The money left cannot reach the cheapest salvage row still on offer (or the balance went below zero): the summary says so in red.
inline bool salvageShortOnCash(long moneyLeft, long cheapestUnchosen, bool infiniteMoney) {
    if (infiniteMoney) return false;
    return moneyLeft < 0 || (cheapestUnchosen >= 0 && moneyLeft < cheapestUnchosen);
}
// The weight on the salvage panel: whole tons ("15"), never "15.000000".
inline std::string tonsText(float tons) { return std::to_string(std::lround(tons)); }
// aListBox::AddItem returns the new index, or the negative TOO_MANY_ITEMS code when the 128-row list is full.
// Checked BEFORE a row is built: each row owns a slot of the fixed 240-slot force-group icon pool.
inline bool salvageRowHasRoom(long itemCount, long maxItems) { return itemCount < maxItems; }
inline bool salvageRowInserted(long addItemResult) { return addItemResult >= 0; }

struct WeaponSupply {
    std::map<long, long> spare, bought;
    bool allows(long cap, const std::map<long, long>& delta) const {
        if (!cap) return true;
        for (const auto& [id, count] : delta) {
            const long s = spare.contains(id) ? spare.at(id) : 0;
            const long b = bought.contains(id) ? bought.at(id) : 0;
            if (count > 0 && count > s + cap - b) return false;
        }
        return true;
    }
    void settle(const std::map<long, long>& delta) {
        for (const auto& [id, count] : delta) {
            const long used = std::clamp(count, 0L, spare[id]);
            spare[id] += count < 0 ? -count : -used;
            bought[id] += std::max(0L, count - used);
        }
    }
    template<class File> void save(File& file) const {
        if (spare.empty() && bought.empty()) return;
        file.writeBlock("WeaponSupply");
        long row = 0;
        auto entries = spare;
        for (const auto& [id, count] : bought) entries.try_emplace(id, 0);
        file.writeIdLong("Count", static_cast<long>(entries.size()));
        for (const auto& [id, count] : entries) {
            const auto key = std::to_string(row++);
            file.writeIdLong("Id" + key, id);
            file.writeIdLong("Spare" + key, count);
            file.writeIdLong("Bought" + key, bought.contains(id) ? bought.at(id) : 0);
        }
    }
    template<class File> void load(File& file) {
        *this = {};
        if (file.seekBlock("WeaponSupply") != 0) return;
        long count = 0;
        file.readIdLong("Count", count);
        for (long row = 0; row < std::clamp(count, 0L, 4096L); ++row) {
            const auto key = std::to_string(row);
            long id = 0, s = 0, b = 0;
            if (file.readIdLong("Id" + key, id) != 0) continue;
            file.readIdLong("Spare" + key, s);
            file.readIdLong("Bought" + key, b);
            spare[id] = std::max(0L, s);
            bought[id] = std::max(0L, b);
        }
    }
};

inline int payoutScaled(int rp, long pct) {
    if (pct == 100) return rp;
    const std::int64_t v = static_cast<std::int64_t>(rp) * static_cast<std::int64_t>(pct) / 100;  // truncates toward zero
    constexpr std::int64_t kLo = INT_MIN, kHi = INT_MAX;
    return static_cast<int>(std::clamp(v, kLo, kHi));
}

inline float salvagePriceFactor(long mode) {
    if (mode == kSalvageGenerous) return 0.6f;
    if (mode == kSalvageScarce) return 1.0f;
    return .8f;  // kSalvageMC2 and any unknown value: stock
}

}  // namespace mc2::rules
