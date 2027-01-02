#include "mission_systems.h"

#include "script_reveal.h"
#include "unit_stance.h"

namespace mc2::systems {

#define MC2_MISSION_SYSTEM(name, tag, version) extern constinit const MissionSystem name;
#include "mission_systems.inc"
#undef MC2_MISSION_SYSTEM

namespace {
// Wrappers: the stance and probe functions are overloaded or take one argument.
Bytes stanceSave() { return mc2::stance::saveSection(); }
void stanceFresh() { mc2::stance::clearAll(); }
bool stanceRestore(std::span<const std::uint8_t> payload, std::uint32_t) { return mc2::stance::restoreSection(payload); }
Bytes probeSave() { return script_reveal::missionProbeCells().saveSection(); }
void probeFresh() { script_reveal::beginMission(); }
bool probeRestore(std::span<const std::uint8_t> payload, std::uint32_t) { return script_reveal::missionProbeCells().restoreSection(payload); }
} // namespace

constinit const MissionSystem stance{"stance", mc2::save::tagStance, mc2::stance::kSectionVersion, stanceSave, stanceFresh, stanceRestore, "stance_section"};
constinit const MissionSystem probe_cells{"probe_cells", mc2::save::tagProbeCells, script_reveal::ProbeCells::kSectionVersion, probeSave, probeFresh,
                                          probeRestore, "probe_cells_section"};

namespace {
#define MC2_MISSION_SYSTEM(name, tag, version) &name,
constexpr const MissionSystem* rows[] = {
#include "mission_systems.inc"
};
#undef MC2_MISSION_SYSTEM
} // namespace

Rows all() { return rows; }

} // namespace mc2::systems
