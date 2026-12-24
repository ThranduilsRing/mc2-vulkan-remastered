// Script fight settings (1173): how a mission script steers one unit's fight (ABL setunitattackrate, setunitautotarget,
// setunitpreferredtarget, orderunitturnto; registered in code/ablmc2.cpp, bound in code/ablmc2_orders.cpp).
// WHAT: per-pilot values the combat code reads (code/warrior_combat.cpp). The default changes nothing: a stock mission never
//   reaches a branch below, saves no SFIT section and folds no byte into the combat state hash.
// Gunnery and attack radius use state the pilot already saves (skills, attackRadius); sensor visibility acts through the
//   object's saved OBJECT_FLAG_SENSOR and is mirrored here for the state hash. The rest is saved in the optional SFIT section
//   (absent = every unit default).
// Pure and engine free so the unit tests include it (tests/unit/test_abl_natives.cpp).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "save_archive.h"

namespace mc2::scriptfight {

struct Settings {
    std::int32_t attackRate = 100;      // percent of the shots the unit takes (0..100)
    std::int32_t shotCredit = 0;        // attack-rate accumulator (0..99): a rate of r takes r shots in every 100, evenly spread
    bool autoTarget = true;             // false: the unit fires only under an attack order, never at a target it chose itself
    bool faceOnly = false;              // the current attack-point order turns the unit (orderunitturnto) and fires nothing
    std::int32_t preferredWID = 0;      // watch id of the preferred target, 0 = none
    std::int32_t preferredClass = -1;   // object class (as objectclass returns) preferred among the unit's attackers, -1 = none
    bool sensorHidden = false;          // setunitsensorvisible(false): the unit's OBJECT_FLAG_SENSOR is off (no sensor contact)
    bool operator==(const Settings&) const = default;
    bool isDefault() const { return *this == Settings{}; }
    // Anything that changes the target the unit picks without an order.
    bool steersTarget() const { return !autoTarget || preferredWID != 0 || preferredClass >= 0; }
};

// One shot attempt: true takes it. A full rate takes every shot and leaves the credit alone (the stock path).
constexpr bool takeShot(std::int32_t rate, std::int32_t& credit) {
    if (rate >= 100) return true;
    if (rate <= 0) return false;
    credit += rate;
    if (credit < 100) return false;
    credit -= 100;
    return true;
}

constexpr std::int32_t clampRate(long rate) { return static_cast<std::int32_t>(std::clamp(rate, 0L, 100L)); }
constexpr long clampGunnery(long skill) { return std::clamp(skill, 0L, 100L); }

// Multiplayer: the fight settings and the two orders act on the host only (it runs the brains and owns the combat; clients get
// the result). Sensor visibility changes what every machine's sensors see, so it is single player only.
constexpr bool allowed(bool multiplayer, bool host) { return !multiplayer || host; }
constexpr bool sensorAllowed(bool multiplayer) { return !multiplayer; }

// Damage of a unit for getunitdamage / getunitdmgpts. A mover's damage is the armour and internal structure it lost (its
// object damage stays 0, which is what the stock getobjectdamage answers for it); a building or turret keeps its object damage.
struct UnitDamage { long points = 0; long percent = 0; };
constexpr UnitDamage moverDamage(float curArmor, float maxArmor, float curInternal, float maxInternal, bool destroyed) {
    const float max = maxArmor + maxInternal;
    const float lost = std::max(0.0f, max - (curArmor + curInternal));
    if (destroyed) return {static_cast<long>(max), 100};
    if (max <= 0.0f) return {0, 0};
    const long pct = static_cast<long>(lost / max * 100.0f);
    return {static_cast<long>(lost), std::clamp(pct, 0L, 100L)};
}
inline UnitDamage objectDamage(float damage, float damageLevel) {
    // the stock getobjectdamage rule: no damage level reads as 100 %
    const long pct = damageLevel > 0.0f ? static_cast<long>(std::floor(damage / damageLevel * 100.0f)) : 100;
    return {static_cast<long>(damage), pct};
}

// How far ahead orderunitturnto puts the point it faces (world units). Past every weapon's reach is not needed: the order fires nothing.
inline constexpr float kTurnPointDistance = 1000.0f;

// SFIT v1 (optional): count, then (warrior index, settings) for every pilot whose settings are not default, by ascending index.
inline constexpr std::uint32_t kSectionVersion = 1;
struct Entry {
    std::uint32_t index = 0;
    Settings settings;
    bool operator==(const Entry&) const = default;
};
inline void fields(save::Archive& a, Settings& s) {
    a(s.attackRate, s.shotCredit, s.autoTarget, s.faceOnly, s.preferredWID, s.preferredClass, s.sensorHidden);
}
inline bool valid(const Settings& s) {
    return s.attackRate >= 0 && s.attackRate <= 100 && s.shotCredit >= 0 && s.shotCredit < 100 && s.preferredClass >= -1 && !s.isDefault();
}
// Empty when every pilot is default (no section is written). Entries must come by ascending index (the caller walks the warrior list).
inline save::Bytes encodeSection(std::span<const Entry> entries) {
    std::vector<Entry> set_;
    for (const auto& e : entries)
        if (!e.settings.isDefault()) set_.push_back(e);
    if (set_.empty()) return {};
    save::Archive a;
    auto n = static_cast<std::uint32_t>(set_.size());
    a(n);
    for (auto& e : set_) { a(e.index); fields(a, e.settings); }
    return a.good() ? a.bytes() : save::Bytes{};
}
// False: refuse the section; `out` is left untouched. maxIndex: the warrior list size.
inline bool decodeSection(std::uint32_t version, std::span<const std::uint8_t> payload, std::uint32_t maxIndex, std::vector<Entry>& out) {
    if (version != kSectionVersion) return false;
    save::Archive a(payload);
    std::uint32_t n = 0;
    a(n);
    if (a.good() && n > maxIndex) a.reject("scriptfight_count");
    std::vector<Entry> staged;
    std::uint32_t last = 0;
    for (std::uint32_t k = 0; a.good() && k < n; ++k) {
        Entry e;
        a(e.index);
        fields(a, e.settings);
        if (!a.good()) break;
        if (e.index >= maxIndex || (k > 0 && e.index <= last) || !valid(e.settings)) { a.reject("scriptfight_entry"); break; }
        last = e.index;
        staged.push_back(e);
    }
    if (!a.finish()) return false;
    out = std::move(staged);
    return true;
}

// Combat state hash: a default unit adds nothing, so every stock hash stays as it was.
inline void hashFields(save::Archive& state, Settings s) {
    if (s.isDefault()) return;
    std::uint32_t tag = 0x54494653u;   // 'SFIT'
    state(tag);
    fields(state, s);
}

}  // namespace mc2::scriptfight

// The live SFIT writer and reader over MechWarrior::warriorList (code/warrior_combat.cpp).
namespace mc2::save {
Bytes saveScriptFightSection();   // empty: every pilot default, no section
// False leaves every pilot untouched (the payload is checked whole first).
bool restoreScriptFightSection(std::span<const std::uint8_t> payload, std::uint32_t version);
void clearScriptFight();          // every pilot default: a load without SFIT
}
