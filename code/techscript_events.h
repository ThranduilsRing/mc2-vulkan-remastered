// TechScript events: the names a `Trigger { event = "..." }` block may use, and what one block holds.
// LEAF header (std only plus the warrior limits): the Special reader and the mission runner share it.
#ifndef CODE_TECHSCRIPT_EVENTS_H
#define CODE_TECHSCRIPT_EVENTS_H

#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

#include "warrior_types.h"

namespace techscript {

enum class Event : uint8_t {
	OnMissionStart, OnTick,
	// the runner polls a bridge read and fires on the change from false to true
	OnAreaEntered, OnObjectiveChanged, OnTimerExpired, OnLowArmor, OnNoWeapons,
	// a unit alarm, stored by MechWarrior::triggerAlarm and delivered at the unit's next brain step
	OnUnitDamaged, OnUnitKilled, OnContact, OnPlayerOrder, OnNoPath, OnMateKilled,
	OnBrainStateEnter, OnOPORDComplete,
	Count
};

inline constexpr std::string_view kEventNames[] = {
	"OnMissionStart", "OnTick", "OnAreaEntered", "OnObjectiveChanged", "OnTimerExpired", "OnLowArmor", "OnNoWeapons",
	"OnUnitDamaged", "OnUnitKilled", "OnContact", "OnPlayerOrder", "OnNoPath", "OnMateKilled",
	"OnBrainStateEnter", "OnOPORDComplete",
};
static_assert(std::size(kEventNames) == static_cast<size_t>(Event::Count), "one name per event");

// Known in the design, not delivered by this engine: a Trigger that names one is refused at load.
inline constexpr std::string_view kRefusedEventNames[] = {
	"OnCommanderKilled", "OnDisorganized", "OnMoraleBreak", "OnEmergencyStart", "OnEmergencyEnd", "OnRequestOrdersFailed",
	"OnCriticalHit", "OnMessage", "OnCampaignStart", "OnCampaignEnd", "OnSalvageChosen",
};

inline bool eventFromName(std::string_view name, Event& out) {
	for (size_t i = 0; i < std::size(kEventNames); ++i)
		if (kEventNames[i] == name) { out = static_cast<Event>(i); return true; }
	return false;
}
inline bool eventRefused(std::string_view name) {
	for (std::string_view n : kRefusedEventNames)
		if (n == name) return true;
	return false;
}

// Unit events keep one bit each in MechBrainRuntime::pendingEventMask (eight bits, eight events).
inline constexpr bool isUnitEvent(Event e) { return e >= Event::OnUnitDamaged && e <= Event::OnOPORDComplete; }
inline constexpr int unitEventBit(Event e) { return static_cast<int>(e) - static_cast<int>(Event::OnUnitDamaged); }
inline constexpr Event unitEventOfBit(int bit) { return static_cast<Event>(static_cast<int>(Event::OnUnitDamaged) + bit); }
static_assert(unitEventBit(Event::OnOPORDComplete) == 7, "the eight unit events fill the eight mask bits");

// The event bit a unit alarm raises; -1 for an alarm that raises none. The destruction of a unit raises none: it is delivered by the
// mission step (unitKilledNote), since the unit's own brain no longer runs.
inline int alarmEventBit(long alarmCode) {
	switch (alarmCode) {
		case PILOT_ALARM_HIT_BY_WEAPONFIRE:				return unitEventBit(Event::OnUnitDamaged);
		case PILOT_ALARM_TARGET_OF_WEAPONFIRE:
		case PILOT_ALARM_NEW_MOVER:						return unitEventBit(Event::OnContact);
		case PILOT_ALARM_PLAYER_ORDER:					return unitEventBit(Event::OnPlayerOrder);
		case PILOT_ALARM_NO_MOVEPATH:					return unitEventBit(Event::OnNoPath);
		case PILOT_ALARM_DEATH_OF_MATE:
		case PILOT_ALARM_FRIENDLY_VEHICLE_DESTROYED:	return unitEventBit(Event::OnMateKilled);
		default:										return -1;
	}
}

// The order co-occurring unit events run in: by the lowest alarm code that raises each (target of weapon fire 0, hit 1, death of a mate 3,
// vehicle destroyed 7, player order, no move path, new mover), then the two events that are no alarm.
inline constexpr int kUnitEventOrder[8] = {
	unitEventBit(Event::OnContact), unitEventBit(Event::OnUnitDamaged), unitEventBit(Event::OnMateKilled), unitEventBit(Event::OnUnitKilled),
	unitEventBit(Event::OnPlayerOrder), unitEventBit(Event::OnNoPath), unitEventBit(Event::OnBrainStateEnter), unitEventBit(Event::OnOPORDComplete)};

// True while a mission runner with a unit-event Trigger exists: a stock mission stores nothing.
extern bool g_unitEventsWanted;

// One `Trigger { }` block. -1: the field was not written.
struct TriggerDecl {
	Event		event = Event::OnTick;
	std::string	run;			// key of the Special to start
	int			area = -1;
	int			objective = -1;
	int			timer = -1;
	int			unit = -1;		// "WarriorN": the warrior index N
	float		threshold = 0.25f;	// OnLowArmor: armor left as a share of the maximum
	float		cooldown = 0.0f;	// seconds before the same trigger may start again
	std::string	file;
	int			line = 0;
};

}  // namespace techscript

#endif  // CODE_TECHSCRIPT_EVENTS_H
