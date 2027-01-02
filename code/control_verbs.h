#pragma once
#include <string>
#include <string_view>

// One row per first word the test-command verb chain accepts (code/missiongui_uicmd*.cpp). No engine includes, so unit tests and
// later transports can read it.
//   readOnly:   the verb's body was read and writes nothing into the battle; in doubt false.
//   recordable: may run while a battle is being recorded (the recorded orders replay it the same way).
// Two verbs that share a first word share the row; it then carries the stricter flags.
struct VerbRow {
    std::string_view name;
    bool readOnly;
    bool recordable;
};

// What one line produced: the ack word, its note and the multi-line payload.
struct UiCmdResult {
    std::string result, note, extra;
};

// Sorted by name (byte order); kVerbsSorted below refuses a table that is not.
inline constexpr VerbRow kVerbs[] = {
    {"abort_reload", false, false},
    {"ai_fight", false, false},
    {"airstrike", false, false},
    {"animate", false, false},
    {"bench_attack", false, false},
    {"bench_freeze", false, false},
    {"bench_output", false, false},
    {"bench_view", false, false},
    {"bench_walk", false, false},
    {"camera", false, true},
    {"camera_follow", false, true},
    {"colour_grade", false, false},
    {"debug_hide", false, false},
    {"debug_view", false, false},
    {"debugview", false, true},
    {"destroy-building", false, false},
    {"drag", false, false},
    {"draw_path", false, false},
    {"end_mission", false, false},
    {"equipment_probe", false, false},
    {"explosion", false, false},
    {"force_state", false, false},
    {"freeze_movers", false, false},
    {"ground", false, false},
    {"hover", false, false},
    {"hudclick", false, false},
    {"hurt", false, false},
    {"info_tab", false, false},
    {"infwatch", false, false},
    {"kill-generator", false, false},
    {"lance_brain", false, false},
    {"light_row", false, false},
    {"light_state", true, true},
    {"list", true, true},
    {"list_appr", false, false},
    {"material_copy", false, false},
    {"material_state", false, false},
    {"mission_status", true, true},
    {"mouse", false, false},
    {"observe", true, true},
    {"order", false, true},
    {"paint", false, false},
    {"pickgrid", false, false},
    {"pilot_fade", false, false},
    {"pipvariant", false, false},
    {"pipwounds", false, false},
    {"pixel", false, false},
    {"press", false, false},
    {"reflection_quality", false, false},
    {"replay_home", false, false},
    {"screenshot", false, true},
    {"select", false, true},
    {"select-object", false, false},
    {"set_light", false, false},
    {"setarmor", false, false},
    {"shadow_feed", false, false},
    {"skip_intro", false, false},
    {"spawn", false, false},
    {"status", true, true},
    {"sun_pitch", false, false},
    {"support", false, false},
    {"support_buy", false, false},
    {"support_page", false, false},
    {"support_state", false, false},
    {"teleport", false, false},
    {"texture_retire", false, false},
    {"time_of_day", false, false},
    {"time_scale", false, false},
    {"toggle_pause", false, false},
    {"tree_fall", false, false},
    {"trees_near", false, false},
    {"tune_look", false, false},
    {"tune_mode", false, false},
    {"tune_set", false, false},
    {"unit", true, true},
    {"walk-unit-offscreen", false, false},
    {"water_debug", false, false},
    {"water_profile", false, false},
    {"wound", false, false},
};

inline constexpr std::size_t kVerbCount = sizeof(kVerbs) / sizeof(kVerbs[0]);

constexpr bool kVerbsSorted() {
    for (std::size_t i = 1; i < kVerbCount; ++i)
        if (!(kVerbs[i - 1].name < kVerbs[i].name)) return false;
    return true;
}
static_assert(kVerbsSorted(), "kVerbs must be sorted by name with no name twice");

// The row for the first word of a command line (a bare word is its own first word); null when none.
inline const VerbRow* findVerb(std::string_view firstWord) {
    firstWord = firstWord.substr(0, firstWord.find_first_of(" \t"));
    std::size_t lo = 0, hi = kVerbCount;
    while (lo < hi) {
        const std::size_t mid = (lo + hi) / 2;
        if (kVerbs[mid].name < firstWord) lo = mid + 1; else hi = mid;
    }
    return lo < kVerbCount && kVerbs[lo].name == firstWord ? &kVerbs[lo] : nullptr;
}
