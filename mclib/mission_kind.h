// mission_kind.h -- what a mission's pack needs from the engine, as named rules. No code asks for a mod's name.
//
// WHY: the game decided by comparing the active mod with "mc1_campaign" / "mw4_campaign" in 17 files. A pack made by a newer
// importer has another name and silently got plain MC2 rules; in a match its converted files would have been sent to the other player.
// HOW: a mod declares itself in mod.json "capabilities" (the list mclib/vfs.cpp already reads): "kind_mc1", "kind_mw4", single
// rules as "rule_<word>", and "own_files" for files converted from the player's own copy of another game.
// OLD CONTENT without a declaration keeps exactly what the name tests gave it (legacy, legacyOwnFiles); any other mod is plain MC2.
// Pure: no engine headers. The mounted mod's answer is kind::mounted (mclib/vfs.cpp).
#pragma once

#include <cstdint>
#include <string_view>

namespace mc2::kind {

enum class Rule : std::uint32_t {
    ScriptMovesSides = 1u << 0,   // a script-held mission changes a unit's side and keeps its commander
    ScriptGoalMarkers = 1u << 1,  // setObjectivePos draws the script's own marker
    ReservedSlots = 1u << 2,      // a unit that never entered play does not count as alive
    FieldGuide = 1u << 3,         // the field guide is part of the mission save; the sensor view is on at the start
    ContractCampaign = 1u << 4,   // contracts: hidden event and grant goals, a finished company is an archive, command centre pages
    NamesFromFiles = 1u << 5,     // a vehicle without a text id takes its name from its file
    MechSalvageOnly = 1u << 6,    // only enemy mechs are salvaged in the campaign
    ServiceShell = 1u << 7,       // service bars, the selected-mech panel, resource points, own pointers
    OtherGameCampaign = 1u << 8,  // no MC2 mech pack belongs in it
};

inline constexpr std::uint32_t allRules = (1u << 9) - 1;   // every bit a row of `words` names

struct Kind {
    std::uint32_t rules = 0;
    constexpr bool has(Rule rule) const { return (rules & static_cast<std::uint32_t>(rule)) != 0; }
    constexpr Kind with(Rule rule) const { return {rules | static_cast<std::uint32_t>(rule)}; }
    constexpr Kind operator|(Kind other) const { return {rules | other.rules}; }
    bool operator==(const Kind&) const = default;
};

// One row per rule: the word a mod writes for that rule alone. A new rule is a new row and a new bit, never a name test.
struct Word { Rule rule; std::string_view capability; };
inline constexpr Word words[] = {
    {Rule::ScriptMovesSides, "rule_script_moves_sides"},
    {Rule::ScriptGoalMarkers, "rule_script_goal_markers"},
    {Rule::ReservedSlots, "rule_reserved_slots"},
    {Rule::FieldGuide, "rule_field_guide"},
    {Rule::ContractCampaign, "rule_contract_campaign"},
    {Rule::NamesFromFiles, "rule_names_from_files"},
    {Rule::MechSalvageOnly, "rule_mech_salvage_only"},
    {Rule::ServiceShell, "rule_service_shell"},
    {Rule::OtherGameCampaign, "rule_other_game_campaign"},
};

// The two rule sets the name tests gave: "kind_mc1" and "kind_mw4".
inline constexpr Kind mc1 = Kind{}.with(Rule::ScriptGoalMarkers).with(Rule::ReservedSlots).with(Rule::MechSalvageOnly)
    .with(Rule::ServiceShell).with(Rule::OtherGameCampaign);
inline constexpr Kind mw4 = Kind{}.with(Rule::ScriptMovesSides).with(Rule::FieldGuide).with(Rule::ContractCampaign)
    .with(Rule::NamesFromFiles).with(Rule::OtherGameCampaign);

// A pack installed before declarations existed: the three ids the engine tested for.
constexpr Kind legacy(std::string_view modId) {
    if (modId == "mc1_campaign") return mc1;
    if (modId == "mw4_campaign") return mw4;
    if (modId == "mw4_battles") return Kind{}.with(Rule::FieldGuide);
    return {};
}

// declared(word): does this mod's own capability list hold the word.
template<class Declared>
constexpr Kind of(std::string_view modId, Declared&& declared) {
    Kind kind = legacy(modId);
    if (declared(std::string_view("kind_mc1"))) kind = kind | mc1;
    if (declared(std::string_view("kind_mw4"))) kind = kind | mw4;
    for (const auto& word : words)
        if (declared(word.capability)) kind = kind.with(word.rule);
    return kind;
}

// The kind of a mounted mod: its declaration, else its legacy id (mclib/vfs.cpp; one lock). The ONE source of a mission's kind is
// the mounted CAMPAIGN mod (PlayerFrontEnd::activeModId), also for a mission that a dependency supplies: that is what the name tests read.
Kind mounted(std::string_view modId);   // declared only: the body (mclib/vfs.cpp) comes with 2140; nobody calls it yet

// Packs of importers older than the "own_files" declaration: the list net/runtime.cpp held, and mw4_battles, which the
// same MechWarrior 4 converter writes from the player's install and which that list had missed.
constexpr bool legacyOwnFiles(std::string_view modId) {
    return modId == "mc1_campaign" || modId == "mw4_campaign" || modId == "mw4_mechs" || modId == "mw4_vehicles" ||
           modId == "mw4_objects" || modId == "bt2018_mechs" || modId == "mw5_mechs" || modId == "mw5-vehicles" ||
           modId == "mw4_battles";
}

// Does this mod hold files converted from the player's own copy of another game. Such files never leave the PC.
constexpr bool ownFiles(std::string_view modId, bool declared) {
    if (modId.ends_with("#scratch")) modId.remove_suffix(8);
    return declared || legacyOwnFiles(modId);
}

}   // namespace mc2::kind
