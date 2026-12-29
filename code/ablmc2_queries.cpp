// ABL native bindings: warrior/contact/weapon queries and setters.
// Declared in ablmc2_internal.h; registered, in order, by initABL in ablmc2.cpp.
#include "objective_script_bridge.h"
#include "ablmc2_internal.h"
#include "abl_script_events.h"
#include "net/runtime.h"
#include "utils/mc2log.h"
#include "Gates/preferences_values.h"
#include "Gates/match_settings.h"
#include <algorithm>
#include <cmath>
#include <algorithm>
#include <iterator>
#include <span>
#include <vector>

void execGetId (void) {

	//	GET ID function:
	//		Returns object id of current object.
	//		PARAMS:	none
	//		RETURN: integer

	long partID = 0;
	if (CurObject)
		partID = CurObject->getPartId();
	ABLi_pushInteger(partID);
}

void execGetTime (void) {

	//	GET TIME function:
	//		Returns current mission(scenario) time.
	//		PARAMS:	none
	//		RETURN: real

	ABLi_pushReal(mission->actualTime);
}

void execGetTimeLeft (void) {

	//	GET TIME function:
	//		Returns mission(scenario) time left.
	//		PARAMS:	none
	//		RETURN: real

	if (mission->m_timeLimit > -1)
		if (mission->m_timeLimit - mission->actualTime > 0)
			ABLi_pushReal(mission->m_timeLimit - mission->actualTime);
		else
			ABLi_pushReal(0.0);
	else
		ABLi_pushReal(-1.0);
}

void execSelectObject (void) {

	//	SELECT OBJECT function:
	//		Sets the specified object as the Current Object.
	//		It returns an error code if it fails, else it returns the
	//		id of the previous current object.
	//				integer		object id
	//		RETURN: integer		object id or error code (-1 = not an object)

	long objectID = ABLi_peekInteger();

	// Remember what the current object is...
	long curObjectID = 0;
	if (CurObject)
		curObjectID = CurObject->getPartId();

	GameObjectPtr newObject = getObject(objectID);
	if (newObject) {
		CurObject = newObject;
		ABLi_pokeInteger(curObjectID);
		}
	else
		ABLi_pokeInteger(-1);
}

void execSelectWarrior (void) {

	//	SELECT WARRIOR function:
	//		Sets the specified warrior as the Current Pilot. All pilot-assumed
	//		ABL functions reference the Current Pilot(Warrior).
	//		It returns an error code if it fails, else it returns the
	//		warrior id of the previous current pilot.
	//				integer				warrior id
	//		RETURN: integer				warrior id or error code (-1 = not a pilot)

	long warriorIndex = ABLi_popInteger();

	// Remember who the current warrior is...
	long curWarriorIndex = 0;
	if (CurWarrior)
		curWarriorIndex = CurWarrior->getIndex();

	CurWarrior = getWarrior(warriorIndex);
	ABLi_pushInteger(curWarriorIndex);
}

void execGetWarriorStatus (void) {

	//	GET WARRIOR STATUS function:
	//		Returns the status of the warrior.
	//		PARAMS:	integer				warrior id 
	//		RETURN: integer				status

	long warriorId = ABLi_peekInteger();

	MechWarriorPtr warrior = getWarrior(warriorId);
	if (warrior)
		ABLi_pokeInteger(warrior->getStatus());
	else
		ABLi_pokeInteger(-1);
}

void execGetContacts (void) {

	//	GET CONTACTS function:
	//		Returns a sorted list of all criteria'd contacts for the pilot.
	//		PARAMS:	integer[]			contact list
	//				integer				contact criteria
	//				integer				sort criteria
	//		RETURN: integer				result code

	const auto output = ABLi_popIntBuf();
	int contactList[MAX_CONTACTS_PER_TEAM] = {};
	long contactCriteria = ABLi_popInteger();
	long sortCriteria = ABLi_popInteger();

	long numContacts = CurObject ? CurObject->getContacts(contactList, contactCriteria, sortCriteria) : 0;
	for (long i = 0; i < numContacts; i++) {
		GameObjectPtr obj = ObjectManager->get(contactList[i]);
		contactList[i] = obj ? obj->getPartId() : 0;
	}
	ABLi_pushInteger(abl::copyIntArray(output, {contactList, static_cast<size_t>(std::max(0L, numContacts))}, "getcontacts_truncated"));
}

void execGetEnemyCount (void) {

	//	GET ENEMY COUNT function:
	//		Returns number of sighted enemies.
	//		PARAMS:	integer				object id
	//		RETURN: integer				result code

	long objectId = ABLi_popInteger();

	long result = -1;
	if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
		if ((objectId >= OBJ_ID_FIRST_TEAM) && (objectId <= OBJ_ID_LAST_TEAM)) {
			TeamPtr team = Team::teams[objectId - OBJ_ID_FIRST_TEAM];
			if (team)
				result = SensorManager->getTeamSensor(team->getId())->numContacts;
		}
		}
	else {
		GameObjectPtr object = getObject(objectId);
		if (object) {
			if (object->isMover()) {
				if (object->getTeam())
					result = SensorManager->getTeamSensor(object->getTeamId())->numContacts;
				}
			else
				switch (object->getObjectClass()) {
					case BUILDING:
					case ARTILLERY:
						if (object->getTeamId() > -1)
							result = SensorManager->getTeamSensor(object->getTeamId())->numContacts;
						break;
				}
		}
	}

	ABLi_pushInteger(result);
}

void execSelectContact (void) {

	//	SELECT CONTACT function:
	//		Sets the specified contact as the Current Contact. All pilot
	//		contact-related ABL functions reference the Current Contact.
	//		The Current Pilot's contact lists are referenced.
	//		PARAMS:	integer				contact handle
	//		RETURN: integer				error code (1 = not a contact)

	long type = ABLi_popInteger();
	long id = ABLi_popInteger();

	long code = -1;
	if (CurObject && CurObject->isMover()) {
		MoverPtr me = static_cast<MoverPtr>(CurObject);
		MoverPtr object = static_cast<MoverPtr>(ObjectManager->findByPartId(id));
		if (object && object->getTeam() && object->getContactStatus(me->getTeam()->getId(), true) != CONTACT_NONE) {
			CurContact = object;
			code = NO_ERR;
			}
		else
			code = 1;
	}

	ABLi_pushInteger(code);
}

void execIsContact (void) {

	long objectId = ABLi_popInteger();
	long criteria = ABLi_popInteger();
	long select = ABLi_popInteger();

	long result = -1;
	if (CurObject && CurObject->isMover() && CurObject->getTeam()) {
		GameObjectPtr object = getObject(objectId);
		if (object && object->isMover() && (SensorManager->getTeamSensor(CurObject->getTeamId())->meetsCriteria(CurObject, static_cast<MoverPtr>(object), criteria))) {
			result = objectId;
			if (select)
				CurContact = object;
			}
		else
			result = 0;
	}

	ABLi_pushInteger(result);
}

void execGetContactId (void) {

	//	GET CONTACT ID function:
	//		Retrieves the current contact's object id number.
	//		PARAMS:	none
	//		RETURN: integer				contact's object id

	long result = 0;
	if (CurContact)
		result = CurContact->getPartId();

	ABLi_pushInteger(result);
}

void execGetContactStatus (void) {

	//	GET CONTACT STATUS function:
	//		Retrieves the contact status of the current contact.
	//		PARAMS:	@integer			is set to tag state, if any
	//		RETURN: integer				contact's status

	auto contactTagged = ABLi_popIntegerPtr();

	if (!contactTagged) {
		abl::reportBadArgument("getcontactstatus", "contactTagged");
		ABLi_pushInteger(0);
		return;
	}
	*contactTagged = 0;

	long status = 0;
	if (CurContact && CurObject->isMover())
		status = (static_cast<MoverPtr>(CurContact))->getContactStatus(CurObject->getTeamId(), true);
	ABLi_pushInteger(status);
}

void execGetContactRelativePosition (void) {

	//	GET CONTACT RELATIVE POSITION function:
	//		Retrieves the range and angle to the current contact.
	//		PARAMS:	@real				is set to the range (in meters) to contact
	//				@real				is set to the angle (in degrees) to contact
	//		RETURN: integer				error code

	float* range = ABLi_popRealPtr();
	float* angle = ABLi_popRealPtr();

	if (!range) {
		abl::reportBadArgument("getcontactrelativeposition", "range");
		ABLi_pushInteger(1);
		return;
	}
	if (!angle) {
		abl::reportBadArgument("getcontactrelativeposition", "angle");
		ABLi_pushInteger(1);
		return;
	}

	*range = -1.0;
	*angle = 0.0;

	long result = 1;
	if (CurContact && CurObject) {
		*range = CurObject->distanceFrom(CurContact->getPosition());
		*angle = CurObject->relFacingTo(CurContact->getPosition());
		result = NO_ERR;
	}

	ABLi_pushInteger(result);
}

void execSetTarget (void) {

	long attackerId = ABLi_popInteger();
	long targetId = ABLi_popInteger();

	GameObjectPtr target = getObject(targetId);
	if ((attackerId >= MIN_UNIT_PART_ID) && (attackerId <= MAX_UNIT_PART_ID)) {
		long numObjects = getMovers(attackerId, moverList);
		for (long i = 0; i < numObjects; i++) {
			MechWarriorPtr pilot = moverList[i]->getPilot();
			if (pilot) {
				pilot->setCurrentTarget(target);
				pilot->getVehicle()->calcFireRanges();
			}
		}
		}
	else {
		GameObjectPtr attacker = getObject(attackerId);
		if (attacker) {
			MechWarriorPtr pilot = (static_cast<MoverPtr>(attacker))->getPilot();
			if (pilot) {
				pilot->setCurrentTarget(target);
				pilot->getVehicle()->calcFireRanges();
			}
		}
	}
}

void execGetTarget (void) {

	long objectId = ABLi_popInteger();

	long partID = 0;
	if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
		}
	else {
		GameObjectPtr object = getObject(objectId);
		if (object && object->isMover()) {
			MechWarriorPtr pilot = (static_cast<MoverPtr>(object))->getPilot();
			if (pilot) {
				GameObjectPtr target = pilot->getCurrentTarget();
				if (target)
					partID = target->getPartId();
			}
		}
	}
	ABLi_pushInteger(partID);
}

static std::vector<int>& weaponQueryScratch() {
	static thread_local std::vector<int> weapons;
	weapons.clear();
	return weapons;
}

void execGetWeaponsReady (void) {

	const auto output = ABLi_popIntBuf();
	int listSize = ABLi_popInteger();

	long result = 0;
	if (CurObject && CurObject->isMover()) {
		auto* mover = static_cast<MoverPtr>(CurObject);
		auto& weapons = weaponQueryScratch();
		if (listSize == -1) {
			weapons.resize(MAX_WEAPONS_PER_MOVER);
		} else {
			if (listSize < 0) {
				abl::reportBadArgument("getweaponsready", "listSize");
				ABLi_pushInteger(0);
				return;
			}
			listSize = static_cast<int>(abl::clampArrayCount(listSize, output.size(), "getweaponsready_truncated"));
			if (listSize) weapons.assign(output.begin(), output.begin() + listSize);
			if (std::ranges::any_of(weapons, [mover](int index) { return !mover->isWeaponIndex(index); })) {
				abl::reportBadArgument("getweaponsready", "weaponIndex");
				ABLi_pushInteger(0);
				return;
			}
		}
		result = mover->getWeaponsReady(weapons.data(), listSize);
		if (result >= 0)
			result = abl::copyIntArray(output, {weapons.data(), static_cast<size_t>(result)}, "getweaponsready_truncated");
	}
	ABLi_pushInteger(result);
}

void execGetWeaponsLocked (void) {

	const auto output = ABLi_popIntBuf();
	int listSize = ABLi_popInteger();

	long result = 0;
	if (CurObject && CurObject->isMover()) {
		auto* mover = static_cast<MoverPtr>(CurObject);
		auto& weapons = weaponQueryScratch();
		if (listSize == -1) {
			weapons.resize(MAX_WEAPONS_PER_MOVER);
		} else {
			if (listSize < 0) {
				abl::reportBadArgument("getweaponslocked", "listSize");
				ABLi_pushInteger(0);
				return;
			}
			listSize = static_cast<int>(abl::clampArrayCount(listSize, output.size(), "getweaponslocked_truncated"));
			if (listSize) weapons.assign(output.begin(), output.begin() + listSize);
			if (std::ranges::any_of(weapons, [mover](int index) { return !mover->isWeaponIndex(index); })) {
				abl::reportBadArgument("getweaponslocked", "weaponIndex");
				ABLi_pushInteger(0);
				return;
			}
		}
		result = mover->getWeaponsLocked(weapons.data(), listSize);
		if (result >= 0)
			result = abl::copyIntArray(output, {weapons.data(), static_cast<size_t>(result)}, "getweaponslocked_truncated");
	}
	ABLi_pushInteger(result);
}

void execGetWeaponsInRange (void) {

	const auto output = ABLi_popIntBuf();
	int listSize = ABLi_popInteger();

	long result = 0;
	if (CurObject && CurObject->isMover()) {
		auto* mover = static_cast<MoverPtr>(CurObject);
		auto& weapons = weaponQueryScratch();
		if (listSize == -1) {
			weapons.resize(MAX_WEAPONS_PER_MOVER);
		} else {
			if (listSize < 0) {
				abl::reportBadArgument("getweaponsinrange", "listSize");
				ABLi_pushInteger(0);
				return;
			}
			listSize = static_cast<int>(abl::clampArrayCount(listSize, output.size(), "getweaponsinrange_truncated"));
			if (listSize) weapons.assign(output.begin(), output.begin() + listSize);
			if (std::ranges::any_of(weapons, [mover](int index) { return !mover->isWeaponIndex(index); })) {
				abl::reportBadArgument("getweaponsinrange", "weaponIndex");
				ABLi_pushInteger(0);
				return;
			}
		}
		auto* target = CurWarrior ? CurWarrior->getCurrentTarget() : nullptr;
		if (target)
			result = mover->getWeaponsInRange(weapons.data(), listSize, CurObject->distanceFrom(target->getPosition()));
		if (result >= 0)
			result = abl::copyIntArray(output, {weapons.data(), static_cast<size_t>(result)}, "getweaponsinrange_truncated");
	}
	ABLi_pushInteger(result);
}

void execGetWeaponShots (void) {

	long weaponIndex = ABLi_popInteger();

	long numShots = 0;
	if (CurObject && CurObject->isMover())
		numShots = (static_cast<MoverPtr>(CurObject))->getWeaponShots(weaponIndex);

	ABLi_pushInteger(numShots);
}

void execGetWeaponRanges (void) {

	//	GET WEAPON RANGES function:
	//		Returns the range in meters for the object's shortest,
	//		optimal and longest weapon ranges.
	//		PARAMS:	integer				object id
	//				real[3]				list to store weapon ranges
	//		RETURN: none

	long objectId = ABLi_popInteger();
	const auto output = ABLi_popRealBuf();
	float rangeList[3] = {};

	GameObjectPtr object = getObject(objectId);
	if (object && object->isMover()) {
		rangeList[0] = (static_cast<MoverPtr>(object))->getMinFireRange();
		rangeList[1] = (static_cast<MoverPtr>(object))->getOptimalFireRange();
		rangeList[2] = (static_cast<MoverPtr>(object))->getMaxFireRange();
		}
	else
		rangeList[0] = rangeList[1] = rangeList[2] = 0.0;
	abl::copyRealArray(output, rangeList, "getweaponranges_truncated");
}

void execGetObjectPosition (void) {

	long objectId = ABLi_popInteger();
	const auto output = ABLi_popRealBuf();
	float coordList[3] = {};

	coordList[0] = 0.0;
	coordList[1] = 0.0;
	coordList[2] = 0.0;
		
	GameObjectPtr obj = getObject(objectId);
	if (obj) {
		glm::vec3 pos = obj->getPosition();
		coordList[0] = pos.x;
		coordList[1] = pos.y;
		coordList[2] = pos.z;
	}
	abl::copyRealArray(output, coordList, "getobjectposition_truncated");
}

void execGetIntegerMemory (void) {

	//	GET MEMORY INTEGER function:
	//		Returns current integer value in memory cell of pilot.
	//		PARAMS:	integer
	//		RETURN: integer

	long memIndex = ABLi_peekInteger();
	if (!CurWarrior) {
		ABLi_pokeInteger(0);
		return;
	}
	ABLi_pokeInteger(CurWarrior->getIntegerMemory(memIndex));
}

void execGetRealMemory (void) {

	//	GET MEMORY REAL function:
	//		Returns current real value in memory cell of pilot.
	//		PARAMS:	integer
	//		RETURN: real

	long memIndex = ABLi_peekInteger();
	if (!CurWarrior) {
		ABLi_pokeReal(0.0f);
		return;
	}
	ABLi_pokeReal(CurWarrior->getRealMemory(memIndex));
}

void execGetAlarmTriggers (void) {

	//	GET ALARM TRIGGERS function:
	//		Returns number of triggers for the current combat event handler.
	//		It also fills the list with all of the trigger ids for this
	//		frame(call).
	//		PARAMS:	integer[]
	//		RETURN: integer

	const auto output = ABLi_popIntBuf();
	int triggers[MAX_ALARM_TRIGGERS] = {};
	// The brain update may already have cleared the history, so the no-path alarm is read from the pending triggers.
	long count = 0;
	if (CurWarrior && CurAlarm >= 0 && CurAlarm < NUM_PILOT_ALARMS) {
		if (CurAlarm == PILOT_ALARM_NO_MOVEPATH && objective_script_bridge::missionIsScriptHeld())
			count = CurWarrior->getAlarmTriggers(CurAlarm, triggers);
		else {
			if (CurAlarm == PILOT_ALARM_PLAYER_ORDER) {
				// Commands issued within one brain interval all stay pending: the script must see the latest (Guard after Move) first.
				count = CurWarrior->getAlarmTriggers(CurAlarm, triggers);
				std::reverse(triggers, triggers + count);
			}
			if (count == 0)
				count = CurWarrior->getEventHistory(CurAlarm, triggers);
		}
	}
	ABLi_pushInteger(abl::copyIntArray(output, {triggers, static_cast<size_t>(count)}, "getalarmtriggers_truncated"));
}

void execGetChallenger (void) {

	//	GET CHALLENGER function:
	//		Returns the challenger for the specified object.
	//		PARAMS:	integer				object id
	//		RETURN: integer				challenger object id

	long objectId = ABLi_popInteger();

	long challengerPartID = 0;
	if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
		}
	else {
		GameObjectPtr object = getObject(objectId);
		if (object) {
			if (object->isMover()) {
				GameObjectPtr challenger = (static_cast<MoverPtr>(object))->getChallenger();
				if (challenger)
					challengerPartID = challenger->getPartId();
			}
		}
	}

	ABLi_pushInteger(challengerPartID);
}

void execGetTimeWithoutOrders (void) {

	//	GET TIME WITHOUT ORDERS function:
	//		Returns the current pilot's time (in secs) without orders.
	//		PARAMS:	none
	//		RETURN: real				time (in seconds)

	ABLi_pushReal(0.0);
	if (CurWarrior) {
		float lastTime = CurWarrior->getTimeOfLastOrders();
		if (lastTime >= 0.0)
			ABLi_pokeReal(scenarioTime - lastTime);
	}
}

void execGetFireRanges (void) {

	//	GET FIRE RANGES function:
	//		Retrieves the current settings for SHORT, MEDIUM and LONG range,
	//		as well as MAX WEAPON range
	//		PARAMS:	@real[4]			sets the game's current ranges (meters)				
	//		RETURN: none

	const auto output = ABLi_popRealBuf();
	float ranges[4] = {};

	ranges[0] = WeaponRange[FIRERANGE_SHORT];
	ranges[1] = WeaponRange[FIRERANGE_MEDIUM];
	ranges[2] = WeaponRange[FIRERANGE_LONG];
	ranges[3] = 250.0; //No one should use this in MC2!
	abl::copyRealArray(output, ranges, "getfireranges_truncated");
}

void execGetAttackers (void) {

	//	GET ATTACKERS function:
	//		Retrieves all objects that have attacked current pilot
	//		in the last x seconds.
	//		PARAMS:	@integer[]			attacker list (make it big!)
	//				real				seconds
	//		RETURN: integer				num attackers

	const auto output = ABLi_popIntBuf();
	const float seconds = ABLi_popReal();
	unsigned int attackers[MAX_ATTACKERS] = {};
	const long count = CurWarrior ? CurWarrior->getAttackers(attackers, seconds) : 0;
	const long written = abl::clampArrayCount(count, output.size(), "getattackers_truncated");
	for (long i = 0; i < written; ++i)
		output[i] = static_cast<int>(attackers[i]);
	ABLi_pushInteger(written);
}

void execGetAttackerInfo (void) {

	//	GET ATTACKER INFO function:
	//		If the object has attacked the current pilot, it returns the #
	//		of seconds since the last attack (FUTURE: may return # of hits,
	//		damage done, etc. thru params). If the object never attacked
	//		'em, returns -1.0.
	//		PARAMS:	integer				attacker id
	//		RETURN: real				seconds since last attack

	unsigned long attackerId = ABLi_popInteger();

	float timeSince = 1000000.0;
	if ((attackerId >= MIN_UNIT_PART_ID) && (attackerId <= MAX_UNIT_PART_ID)) {
		}
	else {
		if (CurWarrior) {
			AttackerRecPtr attackerRec = CurWarrior->getAttackerInfo(attackerId);
			if (attackerRec)
				timeSince = scenarioTime - attackerRec->lastTime;
		}
	}
	ABLi_pushReal(timeSince);
}

void execSetChallenger (void) {

	//	SET CHALLENGER function:
	//		Sets the challenger for the specified object.
	//		PARAMS:	integer				object1
	//				integer				object2 (challenger)
	//		RETURN: integer				error code

	long victimId = ABLi_popInteger();
	long challengerId = ABLi_popInteger();

	long result = NO_ERR;
	
	if ((challengerId >= MIN_UNIT_PART_ID) && (challengerId <= MAX_UNIT_PART_ID)) {
		result = -1;
		}
	else {
		GameObjectPtr challenger = getObject(challengerId);
		GameObjectPtr victim = getObject(victimId);
		if (victim && victim->isMover())
			(static_cast<MoverPtr>(victim))->setChallenger(challenger);
		else
			result = -2;
	}
	ABLi_pushInteger(result);
}

void execSetIntegerMemory (void) {

	long memIndex = ABLi_popInteger();
	long memValue = ABLi_popInteger();
	if (!CurWarrior)
		return;
	CurWarrior->setIntegerMemory(memIndex, memValue);
}

void execSetRealMemory (void) {

	long memIndex = ABLi_popInteger();
	float memValue = ABLi_popReal();
	if (!CurWarrior)
		return;
	CurWarrior->setRealMemory(memIndex, memValue);
}

void execHasMoveGoal (void) {

	bool result = false;
	if (CurWarrior)
		result = (CurWarrior->getMoveNewGoal() && CurWarrior->hasMoveGoal());
	ABLi_pushBoolean(result);
}

void execHasMovePath (void) {

	bool result = false;
	if (CurWarrior)
		result = (CurWarrior->getMovePath() && !CurWarrior->getMoveNewGoal());
	ABLi_pushBoolean(result);
}

void execSortWeapons (void) {

	const auto output = ABLi_popIntBuf();
	long listSize = ABLi_popInteger();
	const long sortType = ABLi_popInteger();
	if (!CurObject || !CurObject->isMover()) return;
	auto* mover = static_cast<MoverPtr>(CurObject);
	if (listSize < -1) {
		abl::reportBadArgument("sortweapons", "listSize");
		return;
	}
	int weapons[MAX_WEAPONS_PER_MOVER] = {};
	long values[MAX_WEAPONS_PER_MOVER] = {};
	const long count = listSize == -1 ? mover->numWeapons : abl::clampArrayCount(listSize,
	    std::min(output.size(), std::size(weapons)), "sortweapons_truncated");
	if (listSize != -1) {
		std::copy_n(output.begin(), count, weapons);
		if (std::ranges::any_of(std::span{weapons, static_cast<size_t>(count)}, [mover](int index) {
			return index != -1 && !mover->isWeaponIndex(index);
		})) {
			abl::reportBadArgument("sortweapons", "weaponIndex");
			return;
		}
		listSize = count;
	}
	if (mover->sortWeapons(weapons, values, listSize, sortType, true) == NO_ERR)
		abl::copyIntArray(output, {weapons, static_cast<size_t>(count)}, "sortweapons_truncated");
}

void execGetVisualRange (void) {

	//	GET VISUAL RANGE function:
	//		Returns visual range of the indicated object (taking into
	//		account the infamous Beagle Probe).
	//		PARAMS:	integer				object id
	//		RETURN: real				range in meters

	long objectId = ABLi_popInteger();

	float range = 0.0;
	GameObjectPtr object = nullptr;
	if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
		range = -1;
		}
	else {
		object = getObject(objectId);
		if (object && object->isMover())
			range = (static_cast<MoverPtr>(object))->getVisualRange();
	}
	ABLi_pushReal(range);
}

void execGetUnitMates (void) {

	//	GET UNIT MATES function:
	//		Returns number and list of unit mates of the specified object.
	//		PARAMS:	integer			object (unit) id
	//				integer[]		object list
	//		RETURN: integer			num objects in unit

	long objectId = ABLi_popInteger();
	const auto output = ABLi_popIntBuf();
	int mateList[MAX_MOVERS] = {};

	long numObjs = 0;
	if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
		long numObjects = getMovers(objectId, moverList);
		for (long i = 0; i < numObjects; i++)
			mateList[i] = moverList[i]->getPartId();
		numObjs = numObjects;
		}
	else {
		GameObjectPtr object = getObject(objectId);
		if (object && object->isMover()) {
			MoverGroupPtr group = (static_cast<MoverPtr>(object))->getGroup();
			if (group) {
				long numObjects = group->getMovers(moverList);
				for (long i = 0; i < numObjects; i++)
					mateList[i] = moverList[i]->getPartId();
				numObjs = numObjects;
			}
		}
	}
	ABLi_pushInteger(abl::copyIntArray(output, {mateList, static_cast<size_t>(numObjs)}, "getunitmates_truncated"));
}

void execGetTacOrder(void) {

	//	GET TACORDER:
	//		Retrieves the current tactical order for the specified object.
	//		Also sets the order time and order parameters, which are passed
	//		as call-by-ref parameters.
	//		PARAMS:	integer				object id
	//				@real				time order was given
	//				integer[]			order parameters (size of list varies by order)
	//		RETURN: integer				tac order code

	long objectId = ABLi_popInteger();
	float* time = ABLi_popRealPtr();
	const auto output = ABLi_popIntBuf();
	int paramList[19] = {};
	if (!output.empty()) std::copy_n(output.begin(), std::min(output.size(), std::size(paramList)), paramList);
	
	long code = 0;
	size_t count = 0;
	if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
		}
	else {
		GameObjectPtr object = getObject(objectId);
		if (object && object->isMover()) {
			MechWarriorPtr pilot = (static_cast<MoverPtr>(object))->getPilot();
			if (pilot) {
				code = pilot->getCurTacOrder()->getParamData(time, paramList);
				GameObjectPtr goalObj = nullptr;
				glm::vec3 goalLoc;
				float goalRange = 0.0;
				paramList[17] = pilot->getMainGoal(goalObj, goalLoc, goalRange);
				paramList[18] = goalObj ? goalObj->getPartId() : 0;
				count = std::size(paramList);
			}
		}
	}

	ABLi_pushInteger(code);
	abl::copyIntArray(output, {paramList, count}, "gettacorder_truncated");
}	

void execGetLastTacOrder(void) {

	//	GET LAST TACORDER:
	//		Retrieves the last tactical order for the specified object.
	//		Also sets the order time and order parameters, which are passed
	//		as call-by-ref parameters.
	//		PARAMS:	integer				object id
	//				@real				time order was given
	//				integer[]			order parameters (size of list varies by order)
	//		RETURN: integer				tac order code

	long objectId = ABLi_popInteger();
	float* time = ABLi_popRealPtr();
	const auto output = ABLi_popIntBuf();
	int paramList[14] = {};
	if (!output.empty()) std::copy_n(output.begin(), std::min(output.size(), std::size(paramList)), paramList);
	
	long code = 0;
	size_t count = 0;
	if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
		}
	else {
		GameObjectPtr object = getObject(objectId);
		if (object && object->isMover()) {
			MechWarriorPtr pilot = (static_cast<MoverPtr>(object))->getPilot();
			if (pilot) {
				code = pilot->getLastTacOrder()->getParamData(time, paramList);
				count = 7;
				switch (static_cast<TacticalOrderCode>(code)) {	// getParamData returns a stored order's own code
					case TACTICAL_ORDER_MOVETO_POINT:
					case TACTICAL_ORDER_GUARD: count = 12; break;
					case TACTICAL_ORDER_MOVETO_OBJECT: count = 10; break;
					case TACTICAL_ORDER_ATTACK_OBJECT: count = 14; break;
					default: break;
				}
			}
		}
	}

	ABLi_pushInteger(code);
	abl::copyIntArray(output, {paramList, count}, "getlasttacorder_truncated");
}

// Movers record a watch ID, turrets record a terrain part ID. Never infer
// ownership from the victim's contacts or team.
static GameObjectPtr recordedShooter(unsigned id) {
	if (id < MIN_TERRAIN_PART_ID)
		return ObjectManager->getByWatchID(id);
	auto* turret = getObject(id);
	return turret && turret->getObjectClass() == TURRET ? turret : nullptr;
}

void execMW4LastAttacker (void) {
	auto* pilot = getSteerablePilot(ABLi_popInteger());
	const float seconds = ABLi_popReal();
	unsigned ids[MAX_ATTACKERS]{};
	const long n = pilot ? pilot->getAttackers(ids, seconds) : 0;
	long part = -1;
	float newest = -1.0f;
	for (long i = 0; i < n; ++i) {
		auto* record = pilot->getAttackerInfo(ids[i]);
		if (!record || record->lastTime < newest) continue;
		newest = record->lastTime;
		auto* shooter = recordedShooter(ids[i]);
		part = !shooter ? -1 : shooter->isMover() && shooter->getCommanderId() == 0 ? 512 : shooter->getPartId();
	}
	ABLi_pushInteger(part);
}

void execMW4NewStrikes (void) {
	// The full attacker list is append-only. The saved ABL array belongs to
	// this spectator, so two simultaneous shooters have independent clocks.
	const auto seen = ABLi_popRealBuf();
	unsigned ids[MAX_ATTACKERS]{};
	const long n = CurWarrior ? CurWarrior->getAttackers(ids, scenarioTime + 1.0f) : 0;
	int strikes = 0;
	for (long i = 0; i < n && static_cast<size_t>(i) < seen.size(); ++i) {
		const auto* record = CurWarrior->getAttackerInfo(ids[i]);
		if (!record || record->lastTime < scenarioTime - 5.0f) continue;
		// Store negative time, reserving zero for an unused slot.
		const float stamp = -record->lastTime - 1.0f;
		if (stamp >= seen[i]) continue;
		seen[i] = stamp;
		auto* shooter = recordedShooter(ids[i]);
		if (shooter && shooter->isMover() && shooter->getCommanderId() == 0) ++strikes;
	}
	ABLi_pushInteger(strikes);
}

void execMW4Difficulty (void) {
	ABLi_pushInteger(std::clamp(mc2::options::simulationDifficulty(), 0L, 3L));
}

void execMW4Strength (void) {
	// Approximate MW4's rating in tenths of a ton, so that 1200 and
	// 2100 are both reachable under their converted contract drop limits.
	float tons = 0;
	for (long i = 0; ObjectManager && i < ObjectManager->getNumMovers(); ++i) {
		auto* unit = ObjectManager->getMover(i);
		if (unit && unit->getExists() && unit->isMech() && unit->getCommanderId() == 0 &&
			!unit->isDestroyed() && !unit->isDisabled())
			tons += unit->getTonnage();
	}
	ABLi_pushInteger(std::lround(tons * 10.0f));
}

// Reports can narrow a search, never bypass contact, allegiance, range or type checks.
static long contactTarget(GameObjectPtr source, float best, int types, std::span<GameObjectPtr> reports = {}) {
	constexpr int vehicle = 1, mech = 2, air = 4, turret = 32, building = 64, unarmed = 128;
	long part = -1;
	auto priority = reports.end();
	if (source && source->getTeam()) {
		const auto consider = [&](GameObjectPtr target, int kind) {
			if (!target || !(types & kind) || !target->getExists() || target->isDestroyed() || target->isDisabled()
				|| !source->getTeam()->isEnemy(target->getTeam())) return;
			const float distance = source->distanceFrom(target->getPosition());
			if (distance > best || (reports.empty() && distance == best && part >= 0)) return;
			const auto rank = std::find(reports.begin(), priority, target);
			if (!reports.empty() && rank == priority) return;
			if (!target->isMover() && (!source->lineOfSight(target) || getObject(target->getPartId()) != target)) return;
			if (reports.empty()) best = distance;
			else priority = rank;
			part = target->getPartId();
		};
		// Keep the existing enemy contact criteria for movers. Unarmed is a
		// modifier on movers, while FT_BUILDING alone permits buildings.
		int contacts[MAX_CONTACTS_PER_TEAM]{};
		const auto count = source->getContacts(contacts, 97, 2);
		for (long i = 0; i < count; ++i) {
			auto* obj = ObjectManager->get(contacts[i]);
			if (!obj || !obj->isMover() || obj->getCommanderId() == 3) continue;
			auto* mover = static_cast<MoverPtr>(obj);
			if (!(types & unarmed) && !mover->numWeapons) continue;
			consider(mover, mover->isMech() ? mech : mover->getMoveType() == MOVETYPE_AIR ? air : vehicle);
		}
		if (types & turret)
			for (long i = 0; i < ObjectManager->getNumTurrets(); ++i)
				consider(ObjectManager->getTurret(i), turret);
		if (types & building)
			for (long i = 0; i < ObjectManager->getNumBuildings(); ++i)
				consider(ObjectManager->getBuilding(i), building);
	}
	return part;
}

void execMW4FindTarget (void) {
	auto* source = getObject(ABLi_popInteger());
	const float range = ABLi_popReal();
	ABLi_pushInteger(contactTarget(source, range, ABLi_popInteger()));
}

void execFindGroupContact (void) {
	const int unit = ABLi_popInteger();
	const float range = ABLi_popReal();
	const int types = ABLi_popInteger();
	const auto roster = ABLi_popIntBuf();
	const int first = ABLi_popInteger();
	const int count = ABLi_popInteger();
	const bool focus = ABLi_popBoolean();
	auto* source = ObjectManager ? getObject(unit, true) : nullptr;
	if (!source || !source->isMover() || !source->getTeam() || source->isDisabled() || source->isDestroyed()
		|| !std::isfinite(range) || range <= 0 || first < 0 || count < 2 || count > MAX_MOVERS
		|| first > roster.size() || count > roster.size() - first) {
		ABLi_pushInteger(-1);
		return;
	}
	const auto group = roster.subspan(first, count);
	if (std::ranges::find(group, source->getPartId()) == group.end()) {
		ABLi_pushInteger(-1);
		return;
	}
	// Read the script's current roster on demand. A removed or captured member
	// cannot keep directing its old squad, and no second roster needs saving.
	std::vector<GameObjectPtr> reports;
	for (int id : group) {
		if (id < MIN_MOVER_PART_ID || id > MAX_MOVER_PART_ID) continue;
		auto* peer = getObject(id, true);
		if (!peer || peer == source || !peer->isMover() || peer->getTeam() != source->getTeam()
			|| peer->isDisabled() || peer->isDestroyed() || peer->getStatus() == OBJECT_STATUS_SHUTDOWN) continue;
		auto* pilot = peer->getPilot();
		if (!pilot) continue;
		const auto report = [&](GameObjectPtr enemy) {
			if (enemy && enemy->getExists() && !enemy->isDisabled() && !enemy->isDestroyed()
				&& source->getTeam()->isEnemy(enemy->getTeam())) reports.push_back(enemy);
		};
		report(ObjectManager->getByWatchID(pilot->reportedTarget()));
		unsigned ids[MAX_ATTACKERS]{};
		const long n = pilot->getAttackers(ids, 5.0f);
		for (long i = 0; i < n; ++i) report(recordedShooter(ids[i]));
		if (!focus && !reports.empty()) break;
	}
	// A shared alert lets each member choose its own nearest eligible contact.
	// Focus instead follows the first eligible report in stable roster order.
	ABLi_pushInteger(reports.empty() ? -1 : focus ? contactTarget(source, range, types, reports)
		: contactTarget(source, range, types));
}

void execFieldPointVisible (void) {
	const int slot = ABLi_popInteger();
	ABLi_pushBoolean(mission && !MPlayer && !mc2::net::active() && mission->fieldGuide.revealed(slot));
}

void execSetGroupMode (void) {
	const int group = ABLi_popInteger();
	const int mode = ABLi_popInteger();
	if (!mission || MPlayer || mc2::net::active() || group < 0 || group >= std::ssize(mission->fieldGuide.modes)) return;
	mission->fieldGuide.modes[group] = mode;
	MC2_LOG(Sim, Info, "MW4 group order group={} mode={}", group, mode);
}

void execGetGroupMode (void) {
	const int group = ABLi_popInteger();
	ABLi_pushInteger(mission && !MPlayer && !mc2::net::active() && group >= 0 && group < std::ssize(mission->fieldGuide.modes)
		? mission->fieldGuide.modes[group] : 0);
}

void execSetFieldPoint (void) {
	const int slot = ABLi_popInteger();
	const float x = ABLi_popReal();
	const float y = ABLi_popReal();
	const int number = ABLi_popInteger();
	const bool visible = ABLi_popBoolean();
	const auto label = ABLi_popCharBuf();
	if (mission && !MPlayer && !mc2::net::active()) mission->fieldGuide.setPoint(slot, x, y, number, visible, label);
}

void execSetFieldFocus (void) {
	const int slot = ABLi_popInteger();
	const int part = ABLi_popInteger();
	if (mission && !MPlayer && !mc2::net::active()) mission->fieldGuide.focus(slot, part);
}
