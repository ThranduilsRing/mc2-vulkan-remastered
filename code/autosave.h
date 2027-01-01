#pragma once
// Rotating autosave: three slots (Autosave1..3.ims) in the save folder, never a manual save's name. writeNext picks the empty slot, else
// the oldest, and asks the caller's saver to write it; the saver is a staged save (Mission::save goes through mc2::saveStaged), so a failed or
// crashed write leaves that slot's previous file and the other slots untouched. Triggers (mission start, timed) are pure decisions.
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace autosave {

inline constexpr int kSlotCount = 3;

enum class Mode { Off = 0, MissionStart = 1, Timed = 2 };   // static setting; the options row is a later lane

// "Autosave1.ims".."Autosave3.ims" (slot is 1-based)
std::string slotFileName(int slot);
// True when a file name is one of the three autosave slot names (case-insensitive); manual saves never match.
bool isSlotName(std::string_view fileName);
// Slot files that exist in dir, newest first (last write time, ties by higher slot number).
std::vector<std::filesystem::path> listNewestFirst(const std::filesystem::path& dir);
// Slot the next write goes to: the first missing slot, else the oldest.
std::filesystem::path nextSlotPath(const std::filesystem::path& dir);
// saver(finalPath) writes a complete save to finalPath (staged) and returns true on success; a throw counts as failure.
// Returns true when the saver reported success and the slot file exists afterwards.
bool writeNext(const std::filesystem::path& dir, const std::function<bool(std::string_view)>& saver);

// Trigger state for one mission.
inline constexpr double kRetrySeconds = 30.0;   // mission seconds between attempts after a failed write (low disk)
struct Trigger {
    double lastWriteTime = -1.0;   // mission seconds of the last successful autosave; <0 before the mission-start write
    double lastAttemptTime = -1.0; // mission seconds of the last attempt; the clock moves past it within one mission
    double retryAt = -1.0;         // after a failed write, no attempt before this mission time
    const void* mission = nullptr; // the Mission object this state belongs to
    void reset(const void* owner = nullptr, double baseline = -1.0) { *this = Trigger{}; mission = owner; lastWriteTime = baseline; }
};
// Re-arms the mission trigger: baseline <0 owes a mission-start write, a loaded save passes its clock so it is not taken for a new mission.
void resetMission(const void* owner, double baseline = -1.0);
// Would an autosave be written now? Does not change t. blocked = cutscene, briefing, multiplayer, paused-by-menu.
// intervalSeconds is the timed period.
bool due(const Trigger& t, Mode mode, double missionSeconds, double intervalSeconds, bool blocked);
// The per-tick call of Mission::updateTickClock. Re-arms for a new mission (another Mission object, or mission time back at or before
// the last attempt: missions reuse one object and start at 0), then returns true when this tick writes. Never on the sim overlap worker:
// the save changes presentation, mouse and progress state, so the worker leaves the trigger armed for Main.
bool beginTick(Trigger& t, const void* mission, Mode mode, double missionSeconds, double intervalSeconds, bool blocked, bool onSimWorker);
// The outcome of the write beginTick asked for: success commits the trigger, failure retries after kRetrySeconds.
void endTick(Trigger& t, double missionSeconds, bool wrote);
// beginTick's answer on Main, without changing t (the overlap kick hands a due tick to Main).
bool wouldWrite(const Trigger& t, const void* mission, Mode mode, double missionSeconds, double intervalSeconds, bool blocked);
// Static setting, defaults Off (the options row comes in a later lane and calls setMode).
Mode currentMode();
void setMode(Mode m);
double currentIntervalSeconds();
void setIntervalSeconds(double seconds);

// The options row (RenderOptions::autosave): 0 Off, 1 Mission start, 2 Every 5 min, 3 Every 10 min. Out of range reads as Off.
Mode modeFromOption(int option);
double intervalFromOption(int option);   // seconds of mission time between timed saves (300 for options 2 and below, 600 for 3)
void applyOption(int option);            // setMode + setIntervalSeconds

// The mode a running mission acts on. No menu loads the in-mission slots yet, so a mission writes none (the option keeps its campaign
// saves); the load menu turns this on.
inline constexpr bool kMissionWritesSlots = false;
inline Mode missionMode() { return kMissionWritesSlots ? currentMode() : Mode::Off; }

} // namespace autosave
