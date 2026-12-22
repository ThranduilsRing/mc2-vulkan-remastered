#pragma once

#include <cstddef>
#include <istream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Stock BV tier table (GAMEPLAY-09.2 first slice): a read-only data model over
// data/defs/ui/battle_value_tiers.fit. Informational only; nothing in the game calls it yet,
// and no value here is sim-visible. The reference-lance maths mirrors code/difficulty_estimate.h,
// whose live estimator the unit test guards against drift.
namespace mc2bv::tiers {

struct Mech {
    std::string name;
    double bv{};
};

struct Tier {
    std::string name;
    double minRatio{};
};

struct Mission {
    std::string id;
    int units{};
    long legacyBv{};
    // Offline-model split (tools/battle_value.py --stock); carried as data only, a different
    // model from LegacyBv, never added to it.
    double mobileBv{}, staticBv{}, waveBv{};
    std::string tier; // tier the reference lance reads against this mission (loader does not recompute it)
};

struct Table {
    int version{};
    int referenceMechs{}; // copies of mechs[referenceMech] in the reference lance
    int referenceMech{};
    double referenceSkill{}; // gunnery and piloting of every reference-lance pilot (0..100 scale)
    double engagementShare{}, skillFloor{}, skillSpan{};
    double aiMultiplier[6]{}; // per AI rule value, as in mc2::difficulty::kAiMultiplier
    double cbillsPerBv{};     // median stock purchase C-bills per offline-model BV (tools/battle_value.py); not the RP economy rate
    std::vector<Mech> mechs;
    std::vector<Tier> tiers;    // easiest first, strictly descending MinRatio, last row 0
    std::vector<Mission> missions;
};

// Strict like mc2bv::readProfile: nullopt on unknown/duplicate/missing keys, bad numbers,
// non-finite or negative values, a count (MechCount/TierCount/MissionCount) that disagrees
// with the sections found, ReferenceMech out of range, tiers not sorted by descending
// MinRatio, or a last tier whose MinRatio is not 0.
std::optional<Table> readTable(std::istream& input);

// Index into Table::missions of the mission with this id; nullopt when the table does not carry it.
std::optional<std::size_t> findMission(const Table&, std::string_view id);

// ReferenceMechs copies of the reference mech at ReferenceSkill: mechs * round(bv) * skill factor.
double referenceLanceStrength(const Table&);

// Lance over mission; 0 when the mission carries no legacy BV to rate against.
double referenceRatio(const Table&, const Mission&, long ai);

// Estimated C-bills to field the mission's hostiles: llround((mobileBv + staticBv + waveBv) * cbillsPerBv);
// 0 when the rate or the BV sum is <= 0. Offline-model basis; the tier basis stays LegacyBv.
long long estimatedCbills(const Table&, const Mission&);

// Index into Table::tiers of the first tier whose MinRatio the ratio reaches; nullopt when ratio <= 0.
std::optional<std::size_t> tierFor(const Table&, double ratio);

} // namespace mc2bv::tiers
