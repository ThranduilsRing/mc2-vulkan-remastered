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
struct Trigger {
    double lastWriteTime = -1.0;   // mission seconds of the last autosave; <0 before the mission-start write
    const void* mission = nullptr; // the Mission object this state belongs to
    void reset() { lastWriteTime = -1.0; }
};
// Decide whether to autosave now. blocked = cutscene, briefing, multiplayer, paused-by-menu. intervalSeconds is the timed period.
bool due(Trigger& t, Mode mode, double missionSeconds, double intervalSeconds, bool blocked);
// The per-tick call of Mission::updateTickClock: re-arms for another mission, then returns true when this tick writes.
bool beginTick(Trigger& t, const void* mission, Mode mode, double missionSeconds, double intervalSeconds, bool blocked, bool onSimWorker);
// The outcome of the write beginTick asked for.
void endTick(Trigger& t, double missionSeconds, bool wrote);
// Static setting, defaults Off (the options row comes in a later lane and calls setMode).
Mode currentMode();
void setMode(Mode m);
double currentIntervalSeconds();
void setIntervalSeconds(double seconds);

// The options row (RenderOptions::autosave): 0 Off, 1 Mission start, 2 Every 5 min, 3 Every 10 min. Out of range reads as Off.
Mode modeFromOption(int option);
double intervalFromOption(int option);   // seconds of mission time between timed saves (300 for options 2 and below, 600 for 3)
void applyOption(int option);            // setMode + setIntervalSeconds

} // namespace autosave
