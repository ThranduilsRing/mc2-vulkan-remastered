// Mech lab rules that decide which rows, slots and labels the lab shows, and when a mech edit is kept or ended.
// Header only, so the offline tests call the same rule as the lab screen and the logistics data.
#pragma once
#include "cmponent.h"

namespace mc2::mechlab_rows {

// #57: only the weapon forms carry weapon statistics; sensors, ECM, probes and engines do not.
constexpr bool isWeaponForm(int form) {
    return form == COMPONENT_FORM_WEAPON || form == COMPONENT_FORM_WEAPON_ENERGY ||
           form == COMPONENT_FORM_WEAPON_BALLISTIC || form == COMPONENT_FORM_WEAPON_MISSILE;
}

// #57: the heat and damage line. Heat sinks show cooling instead; jump jets and armor keep the line; the rest of the
// non-weapons (sensors, ECM, probes, engines) show none.
constexpr bool showsHeatDamageLine(int form) {
    return isWeaponForm(form) || form == COMPONENT_FORM_JUMPJET || form == COMPONENT_FORM_BULK;
}

// #58: the empty jump jet slot stays drawn when the chassis takes jets and none are installed.
constexpr bool showEmptyJumpJetSlot(bool locationView, bool jumpJetsAllowed, bool jetsInstalled) {
    return !locationView && jumpJetsAllowed && !jetsInstalled;
}

// What setMechToModify does with the edit that is open.
enum class EditStep { KeepEdit, EndOpenEditThenSwitch, Switch };
constexpr EditStep editStep(const void* openMech, const void* requested) {
    if (openMech == requested) return EditStep::KeepEdit;
    return openMech ? EditStep::EndOpenEditThenSwitch : EditStep::Switch;
}

// #6: range class 0 to 2 is short, medium, long; anything else shows a dash.
constexpr const char* rangeClassLabel(int rangeType) {
    constexpr const char* kRange[] = {"Short", "Medium", "Long"};
    return rangeType >= 0 && rangeType <= 2 ? kRange[rangeType] : "-";
}

}  // namespace mc2::mechlab_rows
