#pragma once
// BrainExecutionPolicy (architecture lane B4, gamelogic rewrite Phase 5).
//
// One per-mission decision, made at mission load, replaces the ladder of MC2_BRAIN_* feature gates
// (TASKQ / RUNTIME / RUNTIME_APPLY / MISSIONFIT_OPORD / DISPATCH* / INTENT_QUEUE / COMMIT_PHASE / PATROL /
// ENGAGE / FSM / FLOW / ALIAS / VARIANTOF / SCOPE_GLOBAL / VAR_MISSION / SNAPSHOT / INLINE_EMPTY_SKIP).
//
//   Legacy    stock ABL brains only. The brain layer is inert; behaviour is byte-identical to a build
//             without the TechBrain code. Chosen for every mission that authors no brain data. The
//             Omnitech / Carver ABL extensions are native ABL functions registered unconditionally
//             (ablmc2.cpp), so ABL-extended content runs on this path too; it needs no policy of its own.
//   TechBrain the mission or its mod authors brain data: an inline Brain{} block in mission.fit
//             (OPORD / archetype), a <m>_specials.fit TechScript, or a <m>_ai.fit mode table. TechBrain
//             overrides ABL for the units it describes; every other unit keeps its ABL brain.
//
// A mod turns TechScript on for its own missions with one line in its mod.json, "capabilities": ["techscript"]: the mission file or a
// brain sidecar owned by such a mod selects TechBrain on every AI rule (Stock included). Nothing changes for a mod without the line.
// MC2_BRAIN_POLICY=legacy forces Legacy (kill-switch, above the capability); =techbrain forces TechBrain (test fixtures);
// unset or "auto" uses the saved AI rule: Stock keeps the original ABL untouched; Magic Enhanced uses Magic's ABL library 1.45 (and
// authored TechBrain data where a mission has it); TechBrain (ai >= 2) runs the TechBrain layer in every mission.
#include <cstdint>
#include <string_view>
#include <string>

namespace mc2::brainpolicy {

// Mod campaigns need their complete authored library, including stock-named dependencies.
inline bool magicCampaign(std::string_view activeMod) { return activeMod.empty(); }

// The stock files the Magic profile replaces: its corebrain library and the warrior scripts it carries.
inline bool profileKey(std::string_view key) {
	return key == "data/missions/corebrain.abx" ||
		(key.starts_with("data/missions/warriors/") && (key.ends_with(".abl") || key.ends_with(".abi")));
}

// Input is a normalized relative ABL key. Empty means use the original asset. Pure: the profile file the Smarter rule selects,
// whether or not the install has it.
inline std::string magicAsset(std::string_view key, long ai) {
	if (ai != 1 || key.find("..") != std::string_view::npos || !profileKey(key)) return {};
	return std::string("mods/magic-brain-1.45/").append(key);
}

// The same choice against the install's files (`exists` probes a profile path): empty unless the profile file is there, so an
// install without the profile keeps the stock brain.
template <class Exists>
inline std::string magicAsset(std::string_view key, long ai, Exists&& exists) {
	const auto profile = magicAsset(key, ai);
	return profile.empty() || !exists(std::string_view(profile)) ? std::string{} : profile;
}

// True when the Magic profile is installed under `root` ("mods"): its manifest and its corebrain.
bool profileInstalled(std::string_view root = "mods");

enum class Policy : std::uint8_t { Legacy = 0, TechBrain = 1 };

extern Policy g_policy;                 // written only by decide(), on the mission-load thread

inline Policy current() { return g_policy; }
inline bool   techBrain() { return g_policy == Policy::TechBrain; }
// True when a mod's techscript capability alone turned TechBrain on (no AI rule or authored data did): the Smarter-rule fallbacks for
// unauthored units stay off then.
extern bool g_modCapability;
inline bool   modCapabilityOnly() { return g_modCapability; }
// Bumped by every decide(); readers that cache a policy-derived value across ticks compare it to re-derive per mission.
extern std::uint32_t g_generation;
inline std::uint32_t generation() { return g_generation; }
const char*   name(Policy p);

// Decide the policy for the mission being loaded. Call once per Mission::init after the mission.fit
// is resolvable (mod overlay active). missionFitPath is the resolved mission .fit path, missionDir the
// "data/missions/" prefix, missionName the bare mission name. Logs one [BRAIN_POLICY] line.
void decide(std::string_view missionFitPath, std::string_view missionDir, std::string_view missionName);

}  // namespace mc2::brainpolicy
