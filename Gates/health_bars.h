// Health bar visibility modes (Options > Controls > Game > Health bars).
//
// WHAT: the mode -> predicate table behind code/missiongui_update.cpp's DrawBars block. WHY: header-only so the unit test pins every mode.
// 0 Off: no bars from this block (the unit-selection bar the selection code sets itself stays), 1 Targets: today's (the bars on each pilot's
// current target, the default), 2 Damaged: targets plus every unit below full health, 3 Always: every unit. Whether a unit is drawn at all
// (an undetected enemy is not) stays the render path's own contact test, so no extra visibility test is needed here.
#pragma once

namespace mc2::healthbars {

enum Mode { Off = 0, Targets = 1, Damaged = 2, Always = 3 };

inline constexpr bool showTargetBars(int mode) { return mode != Off; }
inline constexpr bool showUnitBar(int mode, bool belowFullHealth) { return mode == Always || (mode == Damaged && belowFullHealth); }
inline constexpr bool needsUnitPass(int mode) { return mode == Damaged || mode == Always; }

}  // namespace mc2::healthbars
