// objective_script_bridge.h -- lets a mission script own the result of an objective (MC1 port).
//
// WHAT: an objective whose condition list holds a BooleanFlagIsSet on kScriptHoldFlag is "script held". Nothing sets that flag, so the
// condition stays UNDETERMINED and the objective keeps waiting until the mission script resolves it with ABL setObjectiveStatus.
// WHY: MC1 mission scripts decide their own objective results; the MC2 condition list cannot express them. Stock missions never carry the
// flag, so for them the legacy setObjectiveStatus path is unchanged. The resolved state is already part of the objective save
// (IsResolved / ResolvedStatus / ChangedStatus), so no save format change.
#pragma once

#include <cctype>
#include <optional>
#include <string_view>

class CObjectives;
class CObjective;

namespace objective_script_bridge {

inline constexpr std::string_view kScriptHoldFlag = "mc1_script_hold";

// The flag id is mission data, written in either case: ASCII case-insensitive, like the flag table.
[[nodiscard]] inline bool isScriptHoldFlag(std::string_view flagId)
{
	if (flagId.size() != kScriptHoldFlag.size()) {
		return false;
	}
	for (size_t i = 0; i < flagId.size(); ++i) {
		const auto a = static_cast<unsigned char>(flagId[i]);
		const auto b = static_cast<unsigned char>(kScriptHoldFlag[i]);
		if (std::tolower(a) != std::tolower(b)) {
			return false;
		}
	}
	return true;
}

// ABL setObjectiveStatus values: 0 INCOMPLETE, 1 SUCCESS, 2 FAILED. They equal objective_status_type (OS_UNDETERMINED/OS_SUCCESSFUL/OS_FAILED).
// Anything else is not an objective result.
[[nodiscard]] inline std::optional<int> ablStatusToObjective(unsigned long ablStatus)
{
	if (ablStatus > 2) {
		return std::nullopt;
	}
	return static_cast<int>(ablStatus);
}

// The allScriptHeld rule over per-objective hold results: non-empty and all true.
template <typename Range>
[[nodiscard]] constexpr bool allHeld(const Range& held)
{
	bool any = false;
	for (const bool h : held) {
		if (!h) {
			return false;
		}
		any = true;
	}
	return any;
}

[[nodiscard]] bool isScriptHeld(const CObjective& objective);

// True when the mission has objectives and every one is script held: the script, not the engine, ends such a mission.
// A mission with no objectives, or any stock objective, is false, so stock missions keep the engine's termination.
[[nodiscard]] bool allScriptHeld(const CObjectives& objectives);

// True while the running mission is an MC1 port mission (every objective script held; read from the mission data, saved with the objectives).
// The MC1-only engine rules (script move orders as main goal, no-move-path trigger read, waiting part-id slots, setRevealed) act only then.
[[nodiscard]] bool missionIsScriptHeld();

// Applies an ABL setObjectiveStatus to the objectiveNum-th objective of `objectives` when it is script held.
// Returns true when applied; false leaves the call to the legacy path.
[[nodiscard]] bool applyScriptStatus(CObjectives& objectives, long objectiveNum, unsigned long ablStatus);

}  // namespace objective_script_bridge
