// TechScript mission runner: the Specials of type "MissionSpecial" and the events of the file's `Trigger { }` blocks.
// One runner per mission, made only for a strict file that has a MissionSpecial or a Trigger: a stock mission has none.
#ifndef CODE_TECHSCRIPT_MISSION_H
#define CODE_TECHSCRIPT_MISSION_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class MechWarrior;
struct MechBrainRuntime;

namespace techscript {

// Reads what the file's Specials and Triggers (brain_special_dispatch.h) say; called by the Special cache at mission load.
void missionRunnerStart();
void missionRunnerStop();
bool missionRunnerActive();
// Runners made since the process started: stays 0 in a stock mission.
uint32_t missionRunnersCreated();

// One game step, right after the mission script: the mission's Specials, then the events the runner polls.
void missionRunnerStep();

// One brain step of a unit that has a runtime, after its own body: delivers the unit events stored since its last step and runs the
// Specials they started. Returns true when a Special of this unit ran (its queued orders are then committed by the caller).
bool deliverUnitEvents(MechWarrior* unit, MechBrainRuntime* rt, int wid);

// How many times trigger number `index` (file order) started its Special.
uint32_t triggerStarts(size_t index);

// A unit destroyed: its brain stops, so the mission step delivers OnUnitKilled, once per unit, whichever path recorded the death.
void unitKilledNote(int warriorIndex, int32_t killerId);

// What a save keeps of the runner, so a loaded mission goes on where it was: running Specials with their WAIT progress, what each
// trigger saw last, and the events stored or owed. Units are named by warrior index, Specials by their place in the mission's index
// (rebuilt from the file on load).
struct RunnerImage {
	struct PollImage { bool seen = false, prev = false; double prevValue = 0.0; uint32_t lastStartMs = 0; bool everStarted = false; uint32_t starts = 0; };
	struct InstanceImage {
		uint32_t entry = 0;
		int32_t owner = 0, trigger = -1;
		bool unitStep = false;
		std::unique_ptr<MechBrainRuntime> flow;
	};
	struct StoredImage { int32_t warrior = 0; std::array<int32_t, 8> ids{}, alarms{}; };
	struct KilledImage { int32_t warrior = 0, killer = 0; };
	bool started = false;
	std::vector<PollImage> polls;
	std::vector<InstanceImage> instances;
	std::vector<StoredImage> stored;
	std::vector<KilledImage> killed;
	std::vector<int32_t> killedDone;
};
// False when no runner is active (a stock mission: nothing to save).
bool missionRunnerExport(RunnerImage& image);
// Whether the image fits the mission's Specials and Triggers (a runner is active, the same Triggers and Specials).
bool missionRunnerAccepts(const RunnerImage& image);
// Replaces the runner's state with the image; the units' runtimes must be restored first, since stored events are keyed by them.
// False (runner left as it was) when the image is not accepted.
bool missionRunnerImport(RunnerImage&& image);

// A read the runner polls: `word` is a bridge read, `arg` its argument (a warrior index for the armor and weapon reads); true when the
// read gave a value. The game reads through the bridge; the tests set their own.
using ReadFn = bool (*)(const char* word, int arg, MechWarrior* unit, double& out);
void setReadHook(ReadFn hook);

}  // namespace techscript

#endif  // CODE_TECHSCRIPT_MISSION_H
