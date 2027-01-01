// Developer and cheat keys in a match, and the switches they leave behind.
// Both games of a match compute the same steps from the agreed orders. A key that changes a unit, the map, the random stream or
// the result on one PC only ends the match, so such a key does nothing there. Keys that only change the picture keep working.
#pragma once
#include <array>
#include <cstddef>
#include <string_view>

namespace mc2::match {

enum class DevKey {
	Collisions, Sensors, MissionSave, MissionLoad, Resources, NeverEnd, KillEnemies, CheatWin, CheatLose,
	StopSteps, RepairTarget, DisableTarget, DamageSelected, RecalcWater,
	CameraAngle, FrameRate, ShadowSoftness,
	Count
};

struct DevKeyRow {
	DevKey key;
	std::string_view id;   // the word in the log row
	bool inMatch;          // true: it only changes this PC's picture
};

inline constexpr std::array<DevKeyRow, static_cast<std::size_t>(DevKey::Count)> devKeys = {{
	{DevKey::Collisions, "collisions", false},           // Ctrl+X
	{DevKey::Sensors, "sensors", false},                 // Ctrl+N
	{DevKey::MissionSave, "mission_save", false},        // Ctrl+Alt+Shift+X
	{DevKey::MissionLoad, "mission_load", false},        // Ctrl+Alt+Shift+Z
	{DevKey::Resources, "resources", false},             // Ctrl+Alt+Shift+P
	{DevKey::NeverEnd, "never_end", false},              // Ctrl+Alt+Shift+C
	{DevKey::KillEnemies, "kill_enemies", false},        // Ctrl+Alt+Shift+K
	{DevKey::CheatWin, "win", false},                    // Ctrl+Alt+Shift+W
	{DevKey::CheatLose, "lose", false},                  // Ctrl+Alt+Shift+L
	{DevKey::StopSteps, "stop_steps", false},            // Ctrl+R
	{DevKey::RepairTarget, "repair_target", false},      // Alt+4
	{DevKey::DisableTarget, "disable_target", false},    // Alt+0
	{DevKey::DamageSelected, "damage_selected", false},  // Ctrl+Alt+Shift+1..0 and -
	{DevKey::RecalcWater, "recalc_water", false},        // Ctrl+Alt+W: draws from the simulation's random stream
	{DevKey::CameraAngle, "camera_angle", true},         // Ctrl+Y
	{DevKey::FrameRate, "frame_rate", true},             // Alt+F
	{DevKey::ShadowSoftness, "shadow_softness", true},   // [ and ]
}};

constexpr const DevKeyRow& row(DevKey key) { return devKeys[static_cast<std::size_t>(key)]; }
// devKeys: may developer keys act at all (gosdebugkeys::devKeysOn); a match then narrows it to the keys that only change the picture.
// Win and lose (three modifiers, so never by accident) end a single-player mission without that switch.
constexpr bool allowed(DevKey key, bool match, bool devKeys = true) {
	if (!match && (key == DevKey::CheatWin || key == DevKey::CheatLose)) return true;
	return devKeys && (!match || row(key).inMatch);
}

// A mission part authored with the keyboard control type (CONTROL_PLAYER, 1) is driven by this PC's keys every step. In a match
// the other PC does not have those keys, and without developer keys nobody meant it: the part becomes CONTROL_BASE (0) and the
// normal rules give it its AI or net control. Any other type comes back unchanged.
inline constexpr int kKeyboardControl = 1;
constexpr int controlFor(int authoredType, bool inMatch, bool devKeys) {
	return authoredType == kKeyboardControl && (inMatch || !devKeys) ? 0 : authoredType;
}

// -rps sets the mission's resource points on one PC: in a match only the mission's own points count, so both PCs start equal.
constexpr long resourcePointsFor(long authored, long startOption, bool inMatch) {
	return startOption > -1 && !inMatch ? startOption : authored;
}


// One log row per press: a held key asks again within this many seconds and stays quiet.
class PressLog {
public:
	bool first(DevKey key, double now) {
		double& last = last_[static_cast<std::size_t>(key)];
		const bool isNew = last < 0.0 || now < last || now - last > 0.25;
		last = now;
		return isNew;
	}
private:
	std::array<double, static_cast<std::size_t>(DevKey::Count)> last_ = [] {
		std::array<double, static_cast<std::size_t>(DevKey::Count)> never{};
		never.fill(-1.0);
		return never;
	}();
};

// Ask this last, when the key is down and has something to act on. It writes `[DEV_KEY v1] key=<id> result=used|refused step=<n>`.
bool mayUse(DevKey key);

// Mission::init calls this before units exist. For a match it sets every switch that the simulation reads and that a key, a start
// option or a loaded save can change to its default; the first mission outside a match gets the player's own values back.
void resetLocalSwitches(bool match);

}  // namespace mc2::match
