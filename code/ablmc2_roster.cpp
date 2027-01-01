#include <algorithm>
#include <iterator>
#include "math/sim_math.h"
#include "net/runtime.h"
#include "net/script_view.h"
#include "../mclib/script_music.h"
// ABL native bindings: text messages, teleport, roster/pilot operations, campaign globals, strike toggles, radius counts, omni stubs, trigger areas and off-map queries.
// Declared in ablmc2_internal.h; registered, in order, by initABL in ablmc2.cpp.
#include "mc2_czstring.h"
#include "ablmc2_internal.h"
#include "content_error.h"
#include "abl_script_events.h"
#include "objective_script_bridge.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "logisticsdata.h"
#include "logisticsmissioninfo.h"
#include "tick_commit.h"
#include <algorithm>
#include <iterator>
#include <span>
#include <string>


#include "mc2fmt.h"
#include "../GameOS/gameos/utils/mc2log.h"


// --- Omnitech ABL extensions ---
// Wrappers for ~40 ABL functions referenced by Omnitech mission-pack scripts
// (corebrain.abx / pbrain.abl) that were never registered in the baseline
// engine. Implementations are best-effort: mission/messaging/economy/mover
// manipulation are functional; GUI support-strike toggles and pilot-file
// creation are safe stubs (pop all args, push default, log). None of these
// may crash or leave the ABL stack unbalanced.

// File-scope state for Omnitech extension functions.
static int   gCampaignGlobalVars[16] = {0};
static bool  gAblAirStrikeEnabled       = true;
static bool  gAblSensorStrikeEnabled    = true;
static bool  gAblArtilleryPieceEnabled  = true;
static bool  gAblRepairTruckEnabled     = true;
static bool  gAblSalvageCraftEnabled    = true;

// Campaign variables outlive the missions of one campaign; a new campaign or a network match starts at zero.
void resetCampaignGlobalVars() { for (int& v : gCampaignGlobalVars) v = 0; }
void saveCampaignGlobalVars(int (&out)[16]) { std::copy(std::begin(gCampaignGlobalVars), std::end(gCampaignGlobalVars), out); }
void restoreCampaignGlobalVars(const int (&in)[16]) { std::copy(std::begin(in), std::end(in), gCampaignGlobalVars); }

static inline void omniTrace (mc2::czstring tag) {
	char s[128];
	mc2::fmt::to_buf(s, "[OMNI] {}", mc2::fmt::safe(tag));
	DEBUGWINS_print(s, 0);
}

// setTextMsg / setLargeMsg: integer type, a text or a string-resource id, integer seconds. The text goes to the screen the way setBisMsg's does
// (the chat lines wrap a long text and stack two in a row) and to the debug window.
static void showScriptMsg (mc2::czstring tag) {

	ABLi_popInteger();  // message type
	ABLStackItem value;
	ABLi_popAnything(&value);
	const int seconds = ABLi_popInteger();

	char resource[1024] = {};
	mc2::czstring text = nullptr;
	if (value.type == std::to_underlying(ABLStackItemType::ABL_STACKITEM_CHAR_PTR) && value.data.characterPtr) {
		text = value.data.characterPtr;
	}
	else if (value.type == std::to_underlying(ABLStackItemType::ABL_STACKITEM_INTEGER)) {
		cLoadString(value.data.integer, resource, sizeof(resource) - 1);
		text = resource;
	}
	if (!text || !text[0])
		return;
	std::string line = text;
	std::replace(line.begin(), line.end(), '&', '\n');
	if (ControlGui::instance)
		ControlGui::instance->setChatText("", line.c_str(), 0xf0000000, 0, seconds);
	char s[512];
	mc2::fmt::to_buf(s, "{} {}", mc2::fmt::safe(tag), mc2::fmt::safe(line.c_str()));
	DEBUGWINS_print(s, 0);
}

void execSetTextMsg (void) {

	//Display short text message (Omnitech).
	//		PARAMS: integer type, any msg, integer seconds
	//		Returns: nothing

	showScriptMsg("[OMNI.TEXT]");
}

void execSetLargeMsg (void) {

	//Display long text message (Omnitech).
	//		PARAMS: integer type, any msg, integer seconds
	//		Returns: nothing

	showScriptMsg("[OMNI.LARGE]");
}

// ABL char arrays need not be nul-terminated.
static std::string popScriptText () {
	const auto text = ABLi_popCharBuf();
	return {text.begin(), std::find(text.begin(), text.end(), '\0')};
}

void execSetBisMsg (void) {
	ABLi_popInteger();  // channel zero in all observed calls
	auto text = popScriptText();
	const int seconds = ABLi_popInteger();
	std::replace(text.begin(), text.end(), '&', '\n');
	if (ControlGui::instance && !text.empty())
		ControlGui::instance->setChatText("", text.c_str(), 0xf0000000, 0, seconds);
}

void execGetPilotPhoto (void) {
	GameObjectPtr obj = getObject(ABLi_popInteger());
	MechWarriorPtr pilot = obj ? obj->getPilot() : nullptr;
	ABLi_pushInteger(pilot ? pilot->getPhotoIndex() : -1);
}

void execGetCurrentTonnage (void) {
	GameObjectPtr obj = getObject(ABLi_popInteger());
	ABLi_pushReal(obj ? obj->getTonnage() : 0.0f);
}

void execSetNewPilot (void) {
	const int partId = ABLi_popInteger();
	auto profile = popScriptText();
	const auto brain = popScriptText();
	if (!mission || !mission->missionInterface || !Commander::home || !LogisticsData::instance || MPlayer || mc2::net::active())
		return;
	GameObjectPtr obj = getObject(partId);
	if (!obj || !obj->isMover() || !obj->getPilot() || obj->getPilot()->getBrain() == g_ablExec->CurModule)
		return;  // replacing the caller would free its executing module
	auto* mover = static_cast<MoverPtr>(obj);
	auto* commander = mover->getCommander();
	if (!commander || !commander->getTeam() || profile.empty() || brain.empty())
		return;

	// Warlords calls this after addMoverToPlayer. Finish the handover using the
	// commander's team. Check both files before loadPilot retires the old pilot.
	FullPathFileName fit(warriorPath, profile.c_str(), ".fit");
	FullPathFileName abl(warriorPath, brain.c_str(), ".abl");
	if (fileExists(fit) && fileExists(abl) && ABLi_preProcess(abl) >= 0)
		mission->tradeMover(mover, commander->getTeam()->getId(), commander->getId(), profile.data(), brain.c_str());
}

void execRemovePlayerMover (void) {
	GameObjectPtr obj = getObject(ABLi_popInteger());
	if (MPlayer || mc2::net::active())
		return;  // "the player" is another commander on every PC of a match
	if (obj && obj->isMover() && Team::home && commanderIdIs(Commander::home, obj->getCommanderId())) {
		auto* mover = static_cast<MoverPtr>(obj);
		Team::home->removeFromRoster(mover);
		if (ControlGui::instance)
			ControlGui::instance->removeMover(mover);
	}
}

// Commit support changes alongside the other HUD updates after the simulation tick.
template<class F> static void scriptSupportUi (F update) {
	if (MPlayer || mc2::net::active())
		return;
	auto apply = [update] { if (ControlGui::instance) update(*ControlGui::instance); };
	if (!mc2::tick::defer(mc2::tick::Queue::MoverUi, apply))
		apply();
}

void execSetSupport (ControlGui::VehicleCommands command) {
	const bool enabled = ABLi_popBoolean();
	scriptSupportUi([=](ControlGui& gui) { gui.setScriptSupport(command, enabled); });
}

void execTogglePlayerSalvage (void) {
	scriptSupportUi([](ControlGui& gui) { gui.toggleScriptSalvage(); });
}

void execSetCallIn (const char* pilot) {
	const bool enabled = ABLi_popBoolean();
	scriptSupportUi([=](ControlGui& gui) { gui.setScriptCallIn(pilot, enabled); });
}

void execSetMissionTune (void) {

	//Change the mission's looping music (Omnitech).
	//		PARAMS: integer tuneId
	//		Returns: nothing

	long tuneId = ABLi_popInteger();
	if (mc2::net::active())
	{
		requestMatchScriptMusic(tuneId, scenarioTime);
		if (soundSystem) soundSystem->playDigitalMusic(tuneId);
	}
	else if (soundSystem)
		soundSystem->playABLDigitalMusic(tuneId);
}

void execAddResourcePoints (void) {

	//Add resource points to the player's RP pool (Omnitech).
	//		PARAMS: integer amount
	//		Returns: nothing

	long amt = ABLi_popInteger();
	if (LogisticsData::instance)
		LogisticsData::instance->addResourcePoints(static_cast<int>(amt));
}

void execAddMoney (void) {

	//Alias for addresourcepoints in Omnitech scripts; a script-held mission of a SaveExtra campaign (MC1) pays C-Bills on a win instead.
	//		PARAMS: integer amount
	//		Returns: nothing

	long amt = ABLi_popInteger();
	if (LogisticsData::instance && !LogisticsData::instance->addScriptMoney(amt))
		LogisticsData::instance->addResourcePoints(static_cast<int>(amt));
}

void execSetTxtBuildingName (void) {

	//Set a building's display name (Omnitech).
	//		PARAMS: integer objectId, char* name
	//		Returns: nothing

	long objectId = ABLi_popInteger();
	char* name = ABLi_popCharPtr();

	GameObjectPtr obj = getObject(objectId);
	if (obj && obj->isMover() && name)
		(static_cast<MoverPtr>(obj))->setName(name);
}

void execAblPrint (void) {

	//Omnitech logging helper. Routes to debug overlay prefixed with file name.
	//		PARAMS: char* file, any value
	//		Returns: nothing

	char* fileName = ABLi_popCharPtr();
	ABLStackItem value;
	ABLi_popAnything(&value);

	char s[512];
	const char* fn = fileName ? fileName : "abl";
	switch (static_cast<ABLStackItemType>(value.type)) {
		case ABLStackItemType::ABL_STACKITEM_CHAR:
			mc2::fmt::to_buf(s, "[ABL:{}] char={:c}", mc2::fmt::safe(fn), mc2::fmt::as_char(value.data.character)); break;
		case ABLStackItemType::ABL_STACKITEM_INTEGER:
			mc2::fmt::to_buf(s, "[ABL:{}] int={:d}", mc2::fmt::safe(fn), mc2::fmt::as_i32(value.data.integer)); break;
		case ABLStackItemType::ABL_STACKITEM_REAL:
			mc2::fmt::to_buf(s, "[ABL:{}] real={:.2f}", mc2::fmt::safe(fn), value.data.real); break;
		case ABLStackItemType::ABL_STACKITEM_BOOLEAN:
			mc2::fmt::to_buf(s, "[ABL:{}] bool={}", mc2::fmt::safe(fn), mc2::fmt::safe(value.data.boolean ? "true" : "false")); break;
		case ABLStackItemType::ABL_STACKITEM_CHAR_PTR:
			mc2::fmt::to_buf(s, "[ABL:{}] str={}", mc2::fmt::safe(fn), mc2::fmt::safe(value.data.characterPtr ? value.data.characterPtr : "")); break;
		default:
			mc2::fmt::to_buf(s, "[ABL:{}] (type={:d})", mc2::fmt::safe(fn), mc2::fmt::as_i32(static_cast<int>(value.type))); break;
	}
	DEBUGWINS_print(s, 0);
}

void execTeleportToPoint (void) {

	//Teleport a mover or object to a world point (Omnitech).
	//		PARAMS: integer partId, real[3] position
	//		Returns: nothing

	long partId = ABLi_popInteger();
	float* coordList = ABLi_popRealPtr();
	if (!coordList)
		return;

	glm::vec3 pos;
	pos.x = coordList[0];
	pos.y = coordList[1];
	pos.z = coordList[2];

	if (isUnitId(partId)) {
		long numObjects = getMovers(partId, moverList);
		for (long i = 0; i < numObjects; i++)
			if (moverList[i])
				moverList[i]->setPosition(pos);
	}
	else {
		GameObjectPtr obj = getObject(partId);
		if (obj)
			obj->setPosition(pos, true);
	}
}

// MW4 scripts transfer units in play, including disabled salvage. Change
// the sensor and roster ownership together, once per actual transfer.
void moveMW4Unit(MoverPtr mover, long teamId, long commander) {
	if (commander < 0 || commander >= MAX_COMMANDERS) return;
	if (mover->getTeamId() != teamId || mover->getCommanderId() != commander) {
		if (auto* group = mover->getGroup()) group->remove(mover);
		mover->setTeamId(teamId, true);
		mover->setCommanderId(commander);
		Team::teams[teamId]->addToRoster(mover);
		ObjectManager->buildMoverLists();
	}
}

void execAddMoverToPlayer (void) {

	//Transfer a mover (or mover-group) to a new team/commander (Omnitech).
	//		PARAMS: integer partId, integer teamId, integer cmdrId
	//		Returns: nothing

	long partId = ABLi_popInteger();
	long teamId = ABLi_popInteger();
	long cmdrId = ABLi_popInteger();

	if (teamId < 0 || teamId >= MAX_TEAMS)
		return;
	TeamPtr team = Team::teams[teamId];
	if (!team)
		return;
	if (cmdrId < 0 || cmdrId >= MAX_COMMANDERS)
		return;

	// MW4: a single wrecked 'mech handed over in a script-held mission is a prize; setMissionCompleted brings it home whole.
	const auto markPrize = [](MoverPtr m) {
		if (m->getObjectType()->getObjectTypeClass() == BATTLEMECH_TYPE && (m->isDestroyed() || m->isDisabled()))
		{
			if (!m->prizeWreck)
				m->prizeLossTeam = m->getTeam();
			m->prizeWreck = true;
		}
	};
	const bool scriptHeld = objective_script_bridge::missionIsScriptHeld();
	const bool mw4 = scriptHeld && PlayerFrontEnd::activeModId() == "mw4_campaign";

	if (isUnitId(partId)) {
		long numObjects = getMovers(partId, moverList);
		for (long i = 0; i < numObjects; i++) {
			MoverPtr m = moverList[i];
			if (!m)
				continue;
			if (scriptHeld && numObjects == 1)
				markPrize(m);
			if (mw4) {
				moveMW4Unit(m, teamId, cmdrId);
				continue;
			}
			m->setTeam(team);
			m->setCommanderId(cmdrId);
			team->addToRoster(m);
		}
	}
	else {
		GameObjectPtr obj = getObject(partId);
		if (obj && obj->isMover()) {
			if (scriptHeld)
				markPrize(static_cast<MoverPtr>(obj));
			if (mw4) {
				moveMW4Unit(static_cast<MoverPtr>(obj), teamId, cmdrId);
				return;
			}
			obj->setTeam(team);
			obj->setCommanderId(cmdrId);
			team->addToRoster(static_cast<MoverPtr>(obj));
		}
	}
}

void execRemoveMoverFromPlayer (void) {

	//Remove a mover (or mover-group) from a team (Omnitech).
	//		PARAMS: integer partId, integer teamId, integer cmdrId
	//		Returns: nothing

	long partId = ABLi_popInteger();
	long teamId = ABLi_popInteger();
	long cmdrId = ABLi_popInteger();
	(void)cmdrId;

	if (teamId < 0 || teamId >= MAX_TEAMS)
		return;
	TeamPtr team = Team::teams[teamId];
	if (!team)
		return;

	if (isUnitId(partId)) {
		long numObjects = getMovers(partId, moverList);
		for (long i = 0; i < numObjects; i++)
			if (moverList[i])
				team->removeFromRoster(moverList[i]);
	}
	else {
		GameObjectPtr obj = getObject(partId);
		if (obj && obj->isMover())
			team->removeFromRoster(static_cast<MoverPtr>(obj));
	}
}

// Gives a unit the named brain script, as Mission::addMover does. A script that is not found or does not compile leaves the unit its
// brain (one log line). A brain that names its own unit swaps once it has returned: replacing it now would free the running module.
static void giveUnitBrain (GameObjectPtr obj, mc2::czstring brainName) {

	if (!obj || !obj->isMover() || !brainName || !brainName[0])
		return;
	MechWarriorPtr pilot = static_cast<MoverPtr>(obj)->getPilot();
	if (!pilot)
		return;
	if (MPlayer || mc2::net::active()) {
		pilot->setBrainName(brainName);  // a match brain is set at creation on every machine
		return;
	}
	FullPathFileName path(warriorPath, brainName, ".abl");
	long numErrors = 0, numLines = 0;
	const long handle = ABLi_preProcess(path, &numErrors, &numLines);
	if (handle < 0 || numErrors != 0) {
		mc2::content::error(mc2::content::Kind::MissionData, brainName, "script brain not found or does not compile; the unit keeps its brain");
		return;
	}
	pilot->setBrainName(brainName);
	// CurModule is the library while a library function runs (ablxstmt.cpp:353), so the run depth says whether this brain is running.
	if (pilot->brainRunDepth > 0)
		pilot->pendingBrainHandle = handle;
	else
		pilot->setBrain(handle);
}

void execSetBrainFixed (void) {

	//Replace a unit's brain script by name (Omnitech). partId -1 = CurObject.
	//		PARAMS: integer partId, char* brainName
	//		Returns: nothing

	long partId = ABLi_popInteger();
	char* brainName = ABLi_popCharPtr();
	if (!brainName)
		return;

	giveUnitBrain((partId == -1) ? CurObject : getObject(partId), brainName);
}

void execSetPartId (void) {

	//MC2X "setpartId" (reap3m6attackdep333x.abl): give a unit a new part id so later scripts can address it (setBrain(3330, ...)).
	//		PARAMS: integer partId, integer newPartId
	//		Returns: nothing. An unknown part id is a no-op.

	long partId = ABLi_popInteger();
	long newPartId = ABLi_popInteger();

	GameObjectPtr obj = (partId == -1) ? CurObject : getObject(partId);
	if (obj)
		ObjectManager->forcePartId(obj, newPartId);
}

void execSetBrainNew (void) {

	//Alias of setbrain (Omnitech).
	//		PARAMS: integer partId, char* brainName
	//		Returns: nothing

	long partId = ABLi_popInteger();
	char* brainName = ABLi_popCharPtr();
	if (!brainName)
		return;

	giveUnitBrain((partId == -1) ? CurObject : getObject(partId), brainName);
}

void execDestroyMechBodyLocation (void) {

	//Destroy a specific mech body location (Omnitech). Safe stub.
	//		PARAMS: integer partId, integer locId
	//		Returns: nothing

	long partId = ABLi_popInteger();
	long locId  = ABLi_popInteger();
	(void)partId; (void)locId;
	omniTrace("destroymechbodylocation (stub)");
}

void execDamageMechArmor (void) {

	//Damage armor on a mech (Omnitech). Safe stub.
	//		PARAMS: integer partId
	//		Returns: nothing

	long partId = ABLi_popInteger();
	(void)partId;
	omniTrace("damagemecharmor (stub)");
}

void execSetMechGesture (void) {

	//Force a mech gesture (Omnitech).
	//		PARAMS: integer partId, integer gestureId
	//		Returns: nothing

	long partId = ABLi_popInteger();
	long gesture = ABLi_popInteger();

	GameObjectPtr obj = getObject(partId);
	if (obj && obj->getObjectClass() == BATTLEMECH)
		(static_cast<BattleMech*>(obj))->setGestureStateGoal(gesture);
}

void execSetUnitForceGroup (void) {

	//Reassign a unit to a force group (Omnitech). Safe stub -- no simple
	//engine hook and corrupting the commander roster is worse than no-op.
	//		PARAMS: integer partId, integer groupId
	//		Returns: nothing

	long partId = ABLi_popInteger();
	long groupId = ABLi_popInteger();
	(void)partId; (void)groupId;
	omniTrace("setunitforcegroup (stub)");
}

void execToggleAirStrike (void) {
	gAblAirStrikeEnabled = !gAblAirStrikeEnabled;
	omniTrace("toggleairstrike");
}

void execToggleSensorStrike (void) {
	gAblSensorStrikeEnabled = !gAblSensorStrikeEnabled;
	omniTrace("togglesensorstrike");
}

void execToggleArtilleryPiece (void) {
	gAblArtilleryPieceEnabled = !gAblArtilleryPieceEnabled;
	omniTrace("toggleartillerypiece");
}

void execToggleRepairTruck (void) {
	gAblRepairTruckEnabled = !gAblRepairTruckEnabled;
	omniTrace("togglerepairtruck");
}

void execToggleSalvageCraft (void) {
	gAblSalvageCraftEnabled = !gAblSalvageCraftEnabled;
	omniTrace("togglesalvagecraft");
}

void execSetRepairTruckEnabled (void) {
	bool on = ABLi_popBoolean();
	gAblRepairTruckEnabled = on;
	omniTrace("setrepairtruckenabled");
}

void execSetSalvageCraftEnabled (void) {
	bool on = ABLi_popBoolean();
	gAblSalvageCraftEnabled = on;
	omniTrace("setsalvagecraftenabled");
}

void execGetTargetRelativePosition (void) {

	//Compute range+angle from CurObject to target (Omnitech).
	//		PARAMS: integer targetId, real* rangeOut, real* angleOut
	//		Returns: nothing

	long targetId = ABLi_popInteger();
	float* rangeOut = ABLi_popRealPtr();
	float* angleOut = ABLi_popRealPtr();

	if (!rangeOut || !angleOut) {
		abl::reportBadArgument("gettargetrelativeposition", !rangeOut ? "rangeOut" : "angleOut");
		return;
	}
	rangeOut[0] = 0.0f;
	angleOut[0] = 0.0f;

	if (!CurObject)
		return;
	GameObjectPtr tgt = getObject(targetId);
	if (!tgt)
		return;

	glm::vec3 myPos = CurObject->getPosition();
	glm::vec3 tgtPos = tgt->getPosition();
	float dx = tgtPos.x - myPos.x;
	float dy = tgtPos.y - myPos.y;
	float range = sqrt(dx * dx + dy * dy);
	float angle = mc2::sim::math::atan2(dy, dx);
	rangeOut[0] = range * metersPerWorldUnit;
	angleOut[0] = angle;
}

void execGetRelativePositionToTarget (void) {

	//Compute a point between CurObject and target at some distance (Omnitech).
	//		PARAMS: integer targetId, real distance, integer flag, real* outPoint
	//		Returns: nothing

	long targetId = ABLi_popInteger();
	float distance = ABLi_popIntegerReal();
	long flag = ABLi_popInteger();
	const auto output = ABLi_popRealBuf();
	float outPoint[3] = {};
	(void)flag;

	if (!CurObject)
		{ abl::copyRealArray(output, outPoint, "getrelativepositiontotarget_truncated"); return; }
	GameObjectPtr tgt = getObject(targetId);
	if (!tgt)
		{ abl::copyRealArray(output, outPoint, "getrelativepositiontotarget_truncated"); return; }

	glm::vec3 myPos = CurObject->getPosition();
	glm::vec3 tgtPos = tgt->getPosition();
	float dx = tgtPos.x - myPos.x;
	float dy = tgtPos.y - myPos.y;
	float len = sqrt(dx * dx + dy * dy);
	if (len > 0.0001f) {
		float nx = dx / len;
		float ny = dy / len;
		outPoint[0] = myPos.x + nx * distance;
		outPoint[1] = myPos.y + ny * distance;
		outPoint[2] = tgtPos.z;
	}
	else {
		outPoint[0] = myPos.x;
		outPoint[1] = myPos.y;
		outPoint[2] = myPos.z;
	}
	abl::copyRealArray(output, outPoint, "getrelativepositiontotarget_truncated");
}

void execNewDistanceToPosition (void) {

	//XY-only distance from a unit/object to a world position (Omnitech).
	//		PARAMS: integer partId, real[3] pos
	//		Returns: real distance (meters)

	long partId = ABLi_popInteger();
	float* coordList = ABLi_popRealPtr();

	ABLi_pushReal(-1.0f);

	if (!coordList)
		return;

	glm::vec3 position2;
	position2 = glm::vec3(0.0f);
	position2.x = coordList[0];
	position2.y = coordList[1];

	if (isUnitId(partId)) {
		long numObjects = getMovers(partId, moverList);
		float minDistance = 3.4E38f;
		for (long i = 0; i < numObjects; i++) {
			MoverPtr m = moverList[i];
			if (!m || !m->getExistsAndAwake())
				continue;
			glm::vec3 p1 = m->getPosition();
			float dx = position2.x - p1.x;
			float dy = position2.y - p1.y;
			float d = sqrt(dx * dx + dy * dy);
			minDistance = std::min(minDistance, d);
		}
		if (minDistance < 3.4E38f)
			ABLi_pokeReal(minDistance * metersPerWorldUnit);
	}
	else {
		GameObjectPtr obj = getObject(partId);
		if (obj) {
			glm::vec3 p1 = obj->getPosition();
			float dx = position2.x - p1.x;
			float dy = position2.y - p1.y;
			float d = sqrt(dx * dx + dy * dy);
			ABLi_pokeReal(d * metersPerWorldUnit);
		}
	}
}

static long countMoversWithinRadius (bool friendly, float radius) {

	if (!CurObject)
		return 0;

	TeamPtr selfTeam = CurObject->getTeam();
	glm::vec3 myPos = CurObject->getPosition();
	float r2 = radius * radius;
	long count = 0;

	for (long t = 0; t < Team::numTeams; t++) {
		TeamPtr team = Team::teams[t];
		if (!team)
			continue;
		long isFriendly = selfTeam ? (selfTeam->getRelation(team) == RELATION_FRIENDLY) : 0;
		if (friendly && !isFriendly)
			continue;
		if (!friendly && (isFriendly || team == selfTeam))
			continue;

		long rosterSize = team->getRosterSize();
		for (long i = 0; i < rosterSize; i++) {
			MoverPtr m = team->getMover(i);
			if (!m || !m->getExistsAndAwake())
				continue;
			glm::vec3 p = m->getPosition();
			float dx = p.x - myPos.x;
			float dy = p.y - myPos.y;
			if (dx * dx + dy * dy <= r2)
				count++;
		}
	}
	return count;
}

void execNumFriendsWithinRadius (void) {

	//Count friendly movers within radius of CurObject (Omnitech).
	//		PARAMS: integer partId (ignored, uses CurObject), real radius
	//		Returns: integer count

	long partId = ABLi_popInteger();
	float radius = ABLi_popIntegerReal();
	(void)partId;
	ABLi_pushInteger(static_cast<int>(countMoversWithinRadius(true, radius)));
}

void execNumEnemiesWithinRadius (void) {

	//Count non-friendly movers within radius of CurObject (Omnitech).
	//		PARAMS: integer partId (ignored), real radius
	//		Returns: integer count

	long partId = ABLi_popInteger();
	float radius = ABLi_popIntegerReal();
	(void)partId;
	ABLi_pushInteger(static_cast<int>(countMoversWithinRadius(false, radius)));
}

void execHasOrderFromPlayer (void) {

	//Stub -- no reliable hook for player-origin tac orders in this branch.
	//		PARAMS: none (scripts use it as a bare identifier)
	//		Returns: bool false

	ABLi_pushBoolean(false);
}

void execIsSelected (void) {

	//Stub -- CurObject selection state not exposed through this shim path.
	//		PARAMS: none
	//		Returns: bool false

	ABLi_pushBoolean(false);
}

void execIsRefit (void) {

	//Is CurObject currently refitting?
	//		PARAMS: none
	//		Returns: bool

	bool result = false;
	if (CurObject && CurObject->isMover()) {
		MoverPtr m = static_cast<MoverPtr>(CurObject);
		result = m->isRefit();
	}
	ABLi_pushBoolean(result);
}

void execNeedsRefit (void) {

	//Does CurObject need refit?
	//		PARAMS: none
	//		Returns: bool

	bool result = false;
	if (CurObject && CurObject->isMover()) {
		MoverPtr m = static_cast<MoverPtr>(CurObject);
		result = m->needsRefit();
	}
	ABLi_pushBoolean(result);
}

void execHirePilot (void) {

	//Add a pilot to the roster (Omnitech). Safe stub.
	//		PARAMS: char* pilotName
	//		Returns: nothing

	char* pilotName = ABLi_popCharPtr();
	(void)pilotName;
	omniTrace("hirepilot (stub)");
}

void execAddNewPilot (void) {

	//Install a new pilot+brain on an existing mover (Omnitech).
	//Pilot-file loading is nontrivial; wiring only the brain is the safe
	//cross-section that keeps AI responsive without corrupting pilot state.
	//		PARAMS: integer partId, char* pilotName, char* brainName
	//		Returns: nothing

	long partId = ABLi_popInteger();
	char* pilotName = ABLi_popCharPtr();
	char* brainName = ABLi_popCharPtr();
	(void)pilotName;

	giveUnitBrain(getObject(partId), brainName);
	omniTrace("addnewpilot");
}

void execAddNewPilotToPlayer (void) {

	//Alias of addnewpilot (Omnitech).
	//		PARAMS: integer partId, char* pilotName, char* brainName
	//		Returns: nothing

	long partId = ABLi_popInteger();
	char* pilotName = ABLi_popCharPtr();
	char* brainName = ABLi_popCharPtr();
	(void)pilotName;

	giveUnitBrain(getObject(partId), brainName);
	omniTrace("addnewpilottoplayer");
}

void execAutoRepairWithinRadius (void) {

	//Repair friendlies within radius (Omnitech). Safe stub.
	//		PARAMS: integer partId, real radius
	//		Returns: nothing

	long partId = ABLi_popInteger();
	float radius = ABLi_popIntegerReal();
	(void)partId; (void)radius;
	omniTrace("autorepairwithinradius (stub)");
}

void execAutoMedicalWithinRadius (void) {

	//Heal friendlies within radius (MC2X mc2xplay.abl). Safe stub, same contract as autorepairwithinradius.
	//		PARAMS: integer partId, real radius
	//		Returns: nothing

	long partId = ABLi_popInteger();
	float radius = ABLi_popIntegerReal();
	(void)partId; (void)radius;
	omniTrace("automedicalwithinradius (stub)");
}

void execAutoScan (void) {

	//MC2X "autoscan" player-brain option (mc2xplay.abl: gates the wolfman auto-repair/capture scan loop).
	//		PARAMS: none
	//		Returns: bool. false = loop off, so the brain just FireAtWill's, which is the stock behaviour.

	omniTrace("autoscan (stub)");
	ABLi_pushBoolean(false);
}

void execScanAreaCapture (void) {

	//Area-scan for capturable objects (Omnitech). Safe stub.
	//		PARAMS: integer-or-real radius
	//		Returns: integer, 0 = scan finished (scripts clear their "not yet scanned" flag on 0)

	float radius = ABLi_popIntegerReal();
	(void)radius;
	omniTrace("scanareacapture (stub)");
	ABLi_pushInteger(0);
}

void execScanAreaRepair (void) {

	//Area-scan for repair targets (Omnitech). Safe stub.
	//		PARAMS: real radius
	//		Returns: nothing

	float radius = ABLi_popIntegerReal();
	(void)radius;
	omniTrace("scanarearepair (stub)");
}

void execSetCampaignGlobalVar (void) {

	//Persist a campaign-scoped integer slot (Omnitech).
	//		PARAMS: integer index, integer value
	//		Returns: nothing

	long idx = ABLi_popInteger();
	long val = ABLi_popInteger();
	if (idx >= 0 && idx < 16)
		gCampaignGlobalVars[idx] = static_cast<int>(val);
}

void execGetCampaignGlobalVar (void) {

	//Read a campaign-scoped integer slot (Omnitech).
	//		PARAMS: integer index
	//		Returns: integer value

	long idx = ABLi_popInteger();
	int val = 0;
	if (idx >= 0 && idx < 16)
		val = gCampaignGlobalVars[idx];
	ABLi_pushInteger(val);
}

void execSetFixedBuildingRp (void) {

	//Assign resource-point reward to a fixed building (Omnitech).
	//RP field is not cleanly exposed in this branch; flag the building
	//capturable as a functional best-effort and log the rp value.
	//		PARAMS: integer partId, integer rp
	//		Returns: nothing

	long partId = ABLi_popInteger();
	long rp = ABLi_popInteger();
	(void)rp;

	GameObjectPtr obj = getObject(partId);
	if (obj && obj->isBuilding())
		obj->setFlag(OBJECT_FLAG_CAPTURABLE, true);
	omniTrace("setfixedbuildingrp");
}

void execGetTimeOfLastStep (void) {

	//Time (scenario seconds) that CurWarrior's last move-order step landed.
	//		PARAMS: none
	//		Returns: real

	float t = 0.0f;
	if (CurWarrior) {
		MoveOrders* mo = CurWarrior->getMoveOrders();
		if (mo)
			t = mo->timeOfLastStep;
	}
	ABLi_pushReal(t);
}

void execIsCurTacOrderMoveOrder (void) {

	//Stub -- tac-order type not plumbed through this shim.
	//		PARAMS: none
	//		Returns: bool false

	ABLi_pushBoolean(false);
}

void execGetCurTacOrderTime (void) {

	//Stub -- tac-order time not plumbed through this shim.
	//		PARAMS: none
	//		Returns: real 0.0

	ABLi_pushReal(0.0f);
}

void execClearMoveOrdersOmni (void) {

	//Clear CurWarrior's move-order queue (Omnitech).
	//		PARAMS: none
	//		Returns: nothing

	if (CurWarrior)
		CurWarrior->clearMoveOrders();
}

// --- Omnitech ABL extensions, tier-2 ---
// Safe stubs for names the Carver5O / Omnitech warriorbrain FSMs call: pop all args and push a
// default on non-void returns, so the ABL parser and stack stay balanced.
//
// magicAttack/Patrol/Guard/Escort and coreWait/Guard/Patrol are deliberately NOT defined natively:
// the stock and MCO brain libraries (corebrain.abx, mco-compat) define them, and a native
// ABLi_addFunction registration would shadow those routines in the global symtable and break the AI
// (docs/observations/2026-04-25-abl-library-shadow-rule.md). Re-enable only for content packs whose
// deployed corebrain.abx lacks these symbols.

void execSetWillRequestHelp (void) {
	// args: b. No return. Pilot-level help-request flag; stubbed.
	ABLi_popBoolean();
}

void execTDebugString (void) {
	// args: C (string). No return. Debug print; route to debug window.
	char* s = ABLi_popCharPtr();
	if (s) {
		if (std::string_view(s).starts_with("[MAGIC_ATTACK]"))
			mc2::fmt::print_err("{} unit={} time={:.2f}\n", mc2::fmt::safe(s),
				mc2::fmt::as_i32(CurWarrior && CurWarrior->getVehicle() ? CurWarrior->getVehicle()->getPartId() : -1), scenarioTime);
		DEBUGWINS_print(s, 0);
	}
}


void execIsDeadOrFled (void) {
	// args: i (partID). Returns: b. Conservative: return false (still in play)
	// unless we can clearly see the object is gone/destroyed.
	long partId = ABLi_popInteger();
	bool deadOrFled = false;
	GameObjectPtr obj = getObject(partId);
	if (!obj) {
		deadOrFled = true;
	} else if (obj->isDestroyed() || obj->isDisabled()) {
		deadOrFled = true;
	}
	ABLi_pushBoolean(deadOrFled);
}

void execPrintTeamStatus (void) {
	// args: i (teamID). No return. Diagnostic; stub.
	ABLi_popInteger();
}

void execMCPrint (void) {

	ABLStackItem value;
	ABLi_popAnything(&value);
	char s[256];
	switch (static_cast<ABLStackItemType>(value.type)) {
		case ABLStackItemType::ABL_STACKITEM_CHAR:
			mc2::fmt::to_buf(s, "char={:c}", mc2::fmt::as_char(value.data.character));
			DEBUGWINS_print(s, 0);
			break;
		case ABLStackItemType::ABL_STACKITEM_INTEGER:
			mc2::fmt::to_buf(s, "int={:d}", mc2::fmt::as_i32(value.data.integer));
			DEBUGWINS_print(s, 0);
			break;
		case ABLStackItemType::ABL_STACKITEM_REAL:
			mc2::fmt::to_buf(s, "real={:.2f}", value.data.real);
			DEBUGWINS_print(s, 0);
			break;
		case ABLStackItemType::ABL_STACKITEM_BOOLEAN:
			mc2::fmt::to_buf(s, "bool={}", mc2::fmt::safe(value.data.boolean ? "true" : "false"));
			DEBUGWINS_print(s, 0);
			break;
		case ABLStackItemType::ABL_STACKITEM_CHAR_PTR:
			mc2::fmt::to_buf(s, "char*={}", mc2::fmt::safe(value.data.characterPtr));
			DEBUGWINS_print(s, 0);
			break;
		case ABLStackItemType::ABL_STACKITEM_INTEGER_PTR:
			mc2::fmt::to_buf(s, "int*={:d},{:d},{:d}", mc2::fmt::as_i32(value.data.integerPtr[0]), mc2::fmt::as_i32(value.data.integerPtr[1]), mc2::fmt::as_i32(value.data.integerPtr[2]));
			DEBUGWINS_print(s, 0);
			break;
		case ABLStackItemType::ABL_STACKITEM_REAL_PTR:
			mc2::fmt::to_buf(s, "real*={:.2f},{:.2f},{:.2f}", value.data.realPtr[0], value.data.realPtr[1], value.data.realPtr[2]);
			DEBUGWINS_print(s, 0);
			break;
		case ABLStackItemType::ABL_STACKITEM_BOOLEAN_PTR:
			mc2::fmt::to_buf(s, "bool*={:d},{:d},{:d}", mc2::fmt::as_i32(value.data.booleanPtr[0]), mc2::fmt::as_i32(value.data.booleanPtr[1]), mc2::fmt::as_i32(value.data.booleanPtr[2]));
			DEBUGWINS_print(s, 0);
			break;	
	}
}

void execGetMissionStatus (void) {

	ABLi_pushInteger(mission->getStatus());
}

void execAddTriggerArea (void) {

	long ULrow = ABLi_popInteger();
	long ULcol = ABLi_popInteger();
	long LRrow = ABLi_popInteger();
	long LRcol = ABLi_popInteger();
	long type = ABLi_popInteger();
	long param = ABLi_popInteger();

	long handle = Mover::triggerAreaMgr->add(ULrow, ULcol, LRrow, LRcol, type, param);
	if (handle == 0)
		Fatal(0, " Too many Trigger Areas ");
	ABLi_pushInteger(handle);
}

void execIsTriggerAreaHit (void) {

	long handle = ABLi_popInteger();
	const bool hit = Mover::triggerAreaMgr->isHit(handle);
	if (Mover::triggerAreaMgr->firstHitAnswer(handle))
		MC2_LOG(Sim, Info, "trigger area {}: the script asks isTriggerAreaHit and is told yes", handle);
	ABLi_pushBoolean(hit);
}

void execResetTriggerArea (void) {

	long handle = ABLi_popInteger();
	Mover::triggerAreaMgr->reset(handle);
}

void execRemoveTriggerArea (void) {

	long handle = ABLi_popInteger();
	Mover::triggerAreaMgr->remove(handle);
}

void execGetWeapons (void) {

	const auto output = ABLi_popIntBuf();
	int weaponList[MAX_WEAPONS_PER_MOVER] = {};
	long infoType = ABLi_popInteger();

	long numWpns = 0;
	if (CurObject && CurObject->isMover()) {
		MoverPtr mover = static_cast<MoverPtr>(CurObject);
		switch (infoType) {
			case 0: {
				for (long curWeapon = mover->numOther; curWeapon < (mover->numOther + mover->numWeapons); curWeapon++)
					if (numWpns < MAX_WEAPONS_PER_MOVER)
						weaponList[numWpns++] = mover->inventory[curWeapon].masterID;
				}
				break;
			case 1: {
				for (long curWeapon = mover->numOther; curWeapon < (mover->numOther + mover->numWeapons); curWeapon++) {
					if (!mover->inventory[curWeapon].disabled && (mover->getWeaponShots(curWeapon) > 0))
						if (numWpns < MAX_WEAPONS_PER_MOVER)
							weaponList[numWpns++] = mover->inventory[curWeapon].masterID;
				}
				#ifdef BUGLOG
				if ((numWpns != mover->numFunctionalWeapons) && BugLog) {
					char s[50];
					mc2::fmt::to_buf(s, "[{:.2f}] ablmc2.execGetWeapons: numWpns != numFunctionalWeapons ({:05d}){}", scenarioTime, mc2::fmt::as_i32(mover->getPartId()), mc2::fmt::safe(mover->getName()));
					BugLog->write(s);
					BugLog->write(" ");
				}
				#endif
				}
				break;
		}
	}
	ABLi_pushInteger(abl::copyIntArray(output, {weaponList, static_cast<size_t>(numWpns)}, "getweapons_truncated"));
}

void execGetWeaponsStatus (void) {

	const auto output = ABLi_popIntBuf();
	int weaponList[MAX_WEAPONS_PER_MOVER] = {};

	long status = 0;
	if (CurObject && CurObject->isMover()) {
		MoverPtr mover = static_cast<MoverPtr>(CurObject);
		if (mover->getPilot()) {
			status = mover->getPilot()->getWeaponsStatus(weaponList);
			abl::copyIntArray(output, weaponList, "getweaponsstatus_truncated");
		}
	}
	ABLi_pushInteger(status);
}

void execSetMoveArea (void) {

	float* center = ABLi_popRealPtr();
	float radius = ABLi_popReal();

	if (!center) {
		if (s_ablArgGuard)
			abl_arg_guard_log("execSetMoveArea", "center");
		return;
	}

	if (CurObject && CurObject->isMover()) {
		glm::vec3 loc;
		loc.x = center[0];
		loc.y = center[1];
		loc.z =  land->getTerrainElevation(loc);
		(static_cast<MoverPtr>(CurObject))->moveCenter = loc;
		(static_cast<MoverPtr>(CurObject))->moveRadius = radius;
	}
}

void execClearTacOrder (void) {

	if (CurObject && CurObject->getPilot())
		CurObject->getPilot()->clearCurTacOrder();
}

void execPlayWave (void) {

	char* fileName = ABLi_popCharPtr();
	long type = ABLi_popInteger();

	if (mc2::net::active())
	{
		matchScriptVoice.queueWave(fileName ? fileName : "", scenarioTime);
		logScriptVoiceRequest("playWave", fileName ? fileName : "");
	}
	soundSystem->playSupportSample(-1, fileName);

	ABLi_pushInteger(0);
}

void execSetWillHelp (void) {

	bool willHelp = ABLi_popBoolean();

	if (!CurWarrior) {
		ABLi_pushInteger(0);
		return;
	}
	bool wasHelping = CurWarrior->getWillHelp();
	CurWarrior->setWillHelp(willHelp);

	ABLi_pushInteger(wasHelping);
}

void execGetLastScan (void) {

	if (!CurWarrior) {
		ABLi_pushInteger(0);
		return;
	}
	GameObjectPtr lastScanTarget = ObjectManager->getByWatchID(CurWarrior->getCoreScanTargetWID());
	long lastScanTargetID = 0;
	if (lastScanTarget)
		lastScanTargetID = lastScanTarget->getPartId();

	ABLi_pushInteger(lastScanTargetID);
}

void execGetMapInfo (void) {

	const auto output = ABLi_popIntBuf();
	int mapInfo[2] = {};

	mapInfo[0] = GameMap->getHeight();
	mapInfo[1] = GameMap->getWidth();
	abl::copyIntArray(output, mapInfo, "getmapinfo_truncated");
}

void execIsOffMap (void) {

	float* worldPos = ABLi_popRealPtr();

	if (s_ablArgGuard && !worldPos) {
		abl_arg_guard_log("execIsOffMap", "worldPos");
		ABLi_pushBoolean(false);
		return;
	}

	glm::vec3 pos;
	pos.x = worldPos[0];
	pos.y = worldPos[1];
	if (pos.x > 999000) {
		if (CurObject)
			pos = CurObject->getPosition();
		else {
			ABLi_pushBoolean(false);
			return;
		}
	}
	int row = 0, col = 0;
	land->worldToCell(pos, row, col);
	ABLi_pushBoolean(GameMap->getOffMap(row, col) ? true : false);
}

void execSetGoalPlanning (void) {

	bool setting = ABLi_popBoolean();

	bool oldSetting = false;
	if (CurObject) {
		oldSetting = (static_cast<MoverPtr>(CurObject))->getPilot()->getUseGoalPlan();
		(static_cast<MoverPtr>(CurObject))->getPilot()->setUseGoalPlan(setting);
		if (oldSetting != setting)
			(static_cast<MoverPtr>(CurObject))->getPilot()->setMainGoal(GOAL_ACTION_NONE, nullptr, nullptr, -1.0);
	}
	ABLi_pushBoolean(oldSetting);
}

void execSetEject (void) {

	bool setting = ABLi_popBoolean();

	bool oldSetting = false;
	if (CurObject) {
		oldSetting = (static_cast<MoverPtr>(CurObject))->getPilot()->getEscapesThruEjection();
		(static_cast<MoverPtr>(CurObject))->getPilot()->setEscapesThruEjection(setting);
	}
	ABLi_pushBoolean(oldSetting);
}

void execSetKeepMoving (void) {

	bool setting = ABLi_popBoolean();

	bool oldSetting = false;
	if (CurObject) {
		oldSetting = (static_cast<MoverPtr>(CurObject))->getPilot()->getKeepMoving();
		(static_cast<MoverPtr>(CurObject))->getPilot()->setKeepMoving(setting);
	}
	ABLi_pushBoolean(oldSetting);
}

void execMW4Event (void) {
	const char* name = ABLi_popCharPtr();
	const auto* data = LogisticsData::instance;
	// The events are this PC's campaign save, which stays loaded through a match and which the other PC does not have.
	const bool recorded = name && data && data->hasCampaignRules() && data->campaignInfo().linear().saveExtra && data->extra.mw4Events.contains(name);
	ABLi_pushBoolean(mc2::net::matchAnswer(mc2::net::active(), recorded, false));
}
