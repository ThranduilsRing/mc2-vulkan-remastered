// code/weapon_ranges.h -- the firing window of one weapon, with the Advanced rules' per-class range overrides applied.
//
// WHAT: weaponRangeWindow(masterId, lo, hi) gives the [min, max] range in meters of the weapon's range band (gamesys.fit [WeaponRanges],
// the global WeaponRanges table) unless the published rules set a custom Short / Medium / Long reach for the weapon's class.
// WHY: every site that asks "how far does this weapon reach" used to index WeaponRanges by the weapon's band; going through one function
// keeps the to-hit gate, the AI's fire ranges, the mech lab and the HUD agreeing. With stock rules it returns WeaponRanges[band] untouched.
#pragma once

// The window of master component `masterId` (a weapon, read from the master list); {0, 0} for a master that is not in a band.
void weaponRangeWindow(long masterId, float& lo, float& hi);
// The same for a caller that already knows the band (the mech lab's component, before any master list exists).
void weaponBandWindow(long masterId, long band, float& lo, float& hi);
inline float weaponMaxRange(long masterId) { float lo = 0, hi = 0; weaponRangeWindow(masterId, lo, hi); return hi; }
// True while any weapon range is customised in the published rules: callers that scale other numbers by the change use it to leave stock alone.
bool weaponRangesCustom();
