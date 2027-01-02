// mission_facts.h -- what a mission really contains, said ONCE: the result type of the one reader (order 2036 writes the reader).
//
// WHY: the career planner, the co-op start, the mod check, the TechScript check, the editor's fault list and the importers each
// planned their own reading of parts, goals and scripts, and would have disagreed with the engine in different places.
// RULE: every one of them takes a Facts; nobody else parses a mission for these questions. "Unknown" is a legal answer and
// must be given where only a running game could tell. Engine-free: the reader works on the files, offline and in the game.
// The reader may ADD fields here before its first user depends on them; after that a new field is a new order.
// Design: A:/Games/mc2-ops/results/foundation-1231.md section 3.
#pragma once

#include "save_archive.h"
#include "../mclib/mission_kind.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::facts {

enum class Verdict : std::uint8_t { Unknown, Free, Fixed };
enum class MoverClass : std::uint8_t { Other, Mech, Vehicle };

// Every way a mission can refer to a unit. A unit with none of them is free to be changed.
enum class Binding : std::uint16_t {
    GoalByPlace = 1 << 0,   // a goal finds "the first mover standing here" (code/objective.cpp:483-510)
    GroupSlot = 1 << 1,     // commander group and mate slot (code/mission_init_load.cpp:890-917)
    ScriptPart = 1 << 2,    // a script names its part id
    WatchId = 1 << 3,       // a script or trigger holds its watch id
    Squad = 1 << 4,         // squad alternatives that depend on difficulty (code/mission_init_parts.cpp:139-227)
    Escort = 1 << 5,
    Route = 1 << 6,         // an authored route or a brain with its own places
    ScriptZone = 1 << 7,    // it starts inside a zone a script asks about
    Dormant = 1 << 8,       // not active or not existing at the start: a reinforcement a script or trigger wakes
    Capturable = 1 << 9,
    SpecialBrain = 1 << 10, // a brain other than the default one
    Unreadable = 1 << 11,   // the text that names or describes it is not understood completely: it counts as bound, never as free
};

// Team or commander a part does not have (the file says -1): never a player's, never group zero.
inline constexpr std::uint32_t kNone = 0xFFFFFFFFu;

struct Unit {
    std::uint32_t part = 0, objectNumber = 0, team = 0, commander = 0, squad = 0, pilot = 0;
    std::string variant, brain;
    MoverClass moverClass = MoverClass::Other;
    bool active = false, exists = false, destroyed = false;
    bool starter = false;                       // a player part able to start: commander 0, team 0, a mover, active, existing, not destroyed
    float x = 0, y = 0;                         // start place, as the goal binding compares it
    std::int32_t group = -1, mate = -1;         // commander group and slot in it; -1 = in none
    std::vector<std::uint32_t> alternatives;    // the object numbers its squad may load instead, by difficulty; empty = none
    std::uint16_t bindings = 0;                 // Binding bits
    Verdict verdict = Verdict::Unknown;
    std::string reason;                         // why it is fixed or unknown, for the person reading the report
};

// How many script commands of each class the mission's scripts use. The class table is TechScript's (order 1986); until that
// table is on main every command counts as unknown, which is the honest answer.
struct ScriptUse { std::uint32_t world = 0, show = 0, local = 0, campaign = 0, refusedInCoop = 0, unknown = 0; };

// A goal that names a unit by the place where it stands (code/objective.cpp readUnit). matches = how many parts stand there.
struct Goal {
    std::uint32_t team = 0, index = 0, condition = 0;
    std::string species;
    float x = 0, y = 0;
    std::uint32_t matches = 0;                  // 0 = the reference finds nothing: the mission is reported; >1 = ambiguous, all are protected
    std::uint32_t unit = 0;                     // the part the engine binds (the first in part order), 0 = none
};

struct Facts {
    std::string mission;
    mc2::kind::Kind kind;               // kind::mounted of the mounted campaign mod: the same one source the start record uses
    std::vector<Unit> units;            // one per part, in part order
    std::uint32_t commanders = 0;       // bit per commander id that owns a part
    std::uint32_t dropWeight = 0;       // tons, as authored (a campaign's purchased capacity is the host's to add)
    std::vector<Goal> goals;
    ScriptUse scripts;
    std::vector<std::string> files;     // every file the reader opened for this mission, sorted: what a fingerprint must cover
    std::vector<std::string> unknown;   // what could not be decided from the files, one line each
    save::Digest digest{};              // of everything above: two PCs with the same files agree on it
};

// What only the object files can tell (the reader stays engine-free): the mover class and the tonnage of an object number.
struct TypeInfo { MoverClass moverClass = MoverClass::Other; std::uint32_t tons = 0; bool known = false; };

struct Inputs {
    mc2::kind::Kind kind{};
    std::function<TypeInfo(std::uint32_t objectNumber, std::string_view csvFile)> type;   // empty = every type is unknown
    // Scripts by file name: a brain is "warriors/<brain>.abl", the mission's own script "<script>.abl"; empty = scripts unread.
    std::function<std::optional<std::string>(std::string_view name)> readFile;
    bool kindKnown = false;   // the caller filled kind from the mounted campaign; else the answer says the kind is unknown
};

// The one reader: the mission's .fit text to Facts. The same call serves the offline tool and the game's loader path.
Facts read(std::string_view mission, std::string_view fitText, const Inputs& inputs);

}   // namespace mc2::facts
