// TechScript mission runner: the Specials of type "MissionSpecial" and the events of the file's `Trigger { }` blocks.
// One runner per mission, made only for a strict file that has a MissionSpecial or a Trigger: a stock mission has none.
#ifndef CODE_TECHSCRIPT_MISSION_H
#define CODE_TECHSCRIPT_MISSION_H

#include <cstddef>
#include <cstdint>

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

// A read the runner polls: `word` is a bridge read, `arg` its argument (a warrior index for the armor and weapon reads); true when the
// read gave a value. The game reads through the bridge; the tests set their own.
using ReadFn = bool (*)(const char* word, int arg, MechWarrior* unit, double& out);
void setReadHook(ReadFn hook);

}  // namespace techscript

#endif  // CODE_TECHSCRIPT_MISSION_H
