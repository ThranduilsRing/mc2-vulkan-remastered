// Pilot mode: one friendly mech driven directly (MechWarrior-style) through the SAME mover control interface the AI uses.
// WHAT: possession state, input sampling, and the view mode (tactical / chase / cockpit). The control mapping itself is
// pilot_drive_core.h (pure, unit-tested).
// WHY: the north star is swapping between MC2 tactical play and cockpit play inside one simulation. Everything here is inert
// unless the dev gate MC2_PILOT_MODE is on, so the stock sim path is untouched.
#pragma once

#include <array>
#include "math/glm_config.h"
#include <optional>
#include <string_view>

class BattleMech;
class GameObject;
class GameTacMap;

namespace mc2::pilot {

enum class View { Tactical, Chase, Cockpit };
struct CockpitLens;                   // pilot_drive_core.h

bool requested();                     // the gate or the option asks for pilot mode (a match still blocks it)
bool enabled();                       // MC2_PILOT_MODE
void sampleFrameInput();              // once per render frame: held keys + pointer into the pending input
void simTickBegin();                  // once per sim tick, before the movers update: applies possess/release/view requests
bool isPossessed(const BattleMech* m);
glm::vec3 moveVector(const BattleMech* m);   // translation direction of the possessed mech: the torso (camera) ground heading
bool holdsBrake(const BattleMech* m);   // the appearance brake: on for every mech but a possessed one that is under throttle
View view();
bool hidesOwnBody(const BattleMech* m);   // the possessed mech seen from its own cockpit eye: its body is not drawn (render only)
std::optional<CockpitLens> cockpitLens();   // the cockpit view is up: its lens (pilot_drive_core.h cockpitLensFor); none in every other view
unsigned long maskDrawFlags(const BattleMech* m, unsigned long drawFlags);   // the possessed mech wears no tactical bar, brackets or name in pilot views (hover and selection set them every frame)
bool possessing();                    // a mech is under pilot control right now (the option on and a mech taken)
bool hudLatchedLive();                // this frame's latched decision: pilot mode on and the HUD reads live sim (true without a hook call: serial draw)
bool drawReadsLiveSim();              // Main, once per frame before the early kick: this frame's HUD reads live sim (latched for drawHud)
void setMenuOpen(bool open);       // the in-mission menu (pause) is open: the pilot yields keys, mouse and screen
bool menuOpen();
void noteMenuPointer(std::string_view what, float mx, float my, int hit, float x0, float y0, float x1, float y1);   // trace only: pointer position and hit button inside the menu / confirm dialog
bool commandKeyPasses(bool isEscape);   // a stock command-table key reaches the tactical handler: always in tactical view, only Esc (the menu) in a pilot view, everything while the menu is open
void noteStockMouseDropped();      // the stock GUI was denied a pointer event this frame (trace only)
bool stockMouseReaches();           // false while the pilot view owns the pointer
bool hidesGui();                   // pilot view owns the screen: the tactical GUI and command bar are hidden
void drawHud(GameTacMap* radarSource = nullptr);                       // screen-space reticle, target bracket and readouts (call from the mission GUI render)
// The MechWarrior 4 display (option "Pilot display", code/pilot_hud_mw4.cpp): drawHud fills one frame of the values its standard panels read
// and hands it over; the drawing reads the mechs and objectives the same way (Main, the tick joined).
struct GroupSet;                      // pilot_weapon_groups.h
struct Mw4HudFrame {
	BattleMech* mech = nullptr;
	float orgX = 0.0f, orgY = 0.0f, w = 1.0f, h = 1.0f;   // the visible part of the window (screen pixels)
	float retX = 0.0f, retY = 0.0f;                        // the reticle (the aim ray's impact point on screen)
	bool aimValid = false, aimBears = true;
	float aimMeters = 0.0f;
	GameObject* aimTarget = nullptr;
	GameObject* lock = nullptr;
	float lockMeters = 0.0f;
	bool lockOnScreen = false;
	float lockX0 = 0.0f, lockY0 = 0.0f, lockX1 = 0.0f, lockY1 = 0.0f;   // the lock's screen box (the standard bracket's corners)
	bool missileLock = false;
	float lockDwell = 0.0f;                                // 0..1 of the missile lock dwell
	float headingX = 0.0f, headingY = 1.0f;                // torso ground heading (+y north)
	float torsoDeg = 0.0f, torsoLimitDeg = 0.0f;
	float pitchDeg = 0.0f, pitchUpDeg = 45.0f, pitchDownDeg = 35.0f;
	float throttle = 0.0f, speedKph = 0.0f, targetKph = 0.0f, maxKph = 0.0f;
	bool blocked = false;
	float heatFrac = 0.0f;
	bool shutdown = false;
	bool jets = false, inAir = false;
	const GroupSet* groups = nullptr;
	unsigned firing = 0;                                   // bit q: group q+1 held this tick
	bool noLock = false;                                   // a lock-required weapon was just asked to fire without a lock
	float radarMeters = 600.0f;
};
void drawHudMw4(const Mw4HudFrame& f);

void noteSlid(const BattleMech* m, float wantedX, float wantedY);      // the sim bent this tick's step along blocked ground (trace only)
void noteBlocked(const BattleMech* m, float wantedX, float wantedY);   // the sim refused this tick's step of the possessed mech (impassable cell): it stops and says BLOCKED
bool suppressCollisionTurn(const BattleMech* m, const GameObject* collider, float turnAround);   // true: the stock tree/terrain-object deflection must not turn the possessed mech (logged)
void noteBolt(const GameObject* owner, float mx, float my, float mz, float tx, float ty, float tz);   // trace only: a bolt of the possessed mech was created: muzzle and end point (world units)
void setFoliageFade(bool on);          // proof fixture: the pilot views hide the foliage on the eye-to-mech line (default on)
bool takeJumpRequest(const BattleMech* m);   // the jump key went down this tick for the possessed mech (consumed on read)
std::optional<std::array<float, 2>> pickJump(BattleMech* m);   // goal cell for that jump, from the torso heading, the reticle distance and passability
int forcedSection();                  // MECH_HIT_SECT*: the section a pilot shot strikes (from the ray's impact height), -1 outside a pilot shot

struct DriveOut { int gesture; float throttlePct, rotate, rotateTorso; };
// Sim side, called from BattleMech::updateMovement for the possessed mech only.
DriveOut driveStep(float turnRateDegPerSec, float torsoYawLimitDeg, float torsoYawRateDegPerSec, float torsoDeg, bool canRun, float dt);

}  // namespace mc2::pilot
