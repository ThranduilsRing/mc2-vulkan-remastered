// ABL native bindings: movement/attack orders and the core* tactical order bindings.
// Declared in ablmc2_internal.h; registered, in order, by initABL in ablmc2.cpp.
#include "ablmc2_internal.h"
#include "abl_script_events.h"
#include "script_fight.h"
#include "mc2fmt.h"
#include <algorithm>
#include <iterator>
#include <span>

void execGetObjects (void) {

	//	GET OBJECTS function:
	//		Returns number and list of unit mates of the specified object.
	//		PARAMS:	integer			object criteria
	//				integer[]		object list
	//		RETURN: integer			num objects in unit

	long criteria = ABLi_popInteger();
	const auto output = ABLi_popIntBuf();

	size_t numObjects = 0;
	const auto append = [&](int id) {
		if (numObjects < output.size()) output[numObjects] = id;
		++numObjects;
	};
	if (!ObjectManager) { ABLi_pushInteger(0); return; }
	switch (criteria) {
		case 0: {
			// MOVERS
			long listSize = ObjectManager->getNumMovers();
			for (long i = 0; i < listSize; i++) {
				MoverPtr mover = ObjectManager->getMover(i);
				if (mover && mover->getExists())
					append(mover->getPartId());
			}
			}
			break;
		case 1: {
			// TERRAIN OBJECTS
			long listSize = ObjectManager->getNumTerrainObjects();
			for (long i = 0; i < listSize; i++) {
				TerrainObjectPtr terObj = ObjectManager->getTerrainObject(i);
				if (terObj) {
					append(terObj->getPartId());
				}
			}
			}
			break;
		case 2: {
			// BUILDINGS
			long listSize = ObjectManager->getNumBuildings();
			for (long i = 0; i < listSize; i++) {
				BuildingPtr building = ObjectManager->getBuilding(i);
				if (building) {
					append(building->getPartId());
				}
			}
			}
			break;
		case 3: {
			// TURRETS
			long listSize = ObjectManager->getNumTurrets();
			for (long i = 0; i < listSize; i++) {
				TurretPtr turret = ObjectManager->getTurret(i);
				if (turret) {
					append(turret->getPartId());
				}
			}
			}
			break;
		case 4: {
			// GATES
			long listSize = ObjectManager->getNumGates();
			for (long i = 0; i < listSize; i++) {
				GatePtr gate = ObjectManager->getGate(i);
				if (gate) {
					append(gate->getPartId());
				}
			}
			}
			break;
		case 5: {
			// ALL TERRAIN OBJECTS, including buildings, turrets and gates
			long listSize = ObjectManager->getNumTerrainObjects();
			for (long i = 0; i < listSize; i++) {
				TerrainObjectPtr terObj = ObjectManager->getTerrainObject(i);
				if (terObj) {
					append(terObj->getPartId());
				}
			}
			listSize = ObjectManager->getNumBuildings();
			for (int i = 0; i < listSize; i++) {
				BuildingPtr building = ObjectManager->getBuilding(i);
				if (building) {
					append(building->getPartId());
				}
			}
			listSize = ObjectManager->getNumTurrets();
			for (int i = 0; i < listSize; i++) {
				TurretPtr turret = ObjectManager->getTurret(i);
				if (turret) {
					append(turret->getPartId());
				}
			}
			listSize = ObjectManager->getNumGates();
			for (int i = 0; i < listSize; i++) {
				GatePtr gate = ObjectManager->getGate(i);
				if (gate) {
					append(gate->getPartId());
				}
			}
			}
			break;
	}
	
	ABLi_pushInteger(abl::clampArrayCount(static_cast<long>(numObjects), output.size(), "getobjects_truncated"));
}

void execOrderWait (void) {

	float seconds = ABLi_popReal();
	bool clearLastTarget = ABLi_peekBoolean();

	if (ABLi_getSkipOrder()) {
		ABLi_pokeInteger(1);
		return;
	}

	long result = TACORDER_FAILURE;
	result = CurWarrior->orderWait(false, ORDER_ORIGIN_COMMANDER, double2long(seconds), clearLastTarget);
	ABLi_pokeInteger(result);
}

void execOrderMoveTo (void) {

	//	MOVE TO POINT tactical order:
	//		Set tactical order to move to specified location, using the
	//		current attitude orders and other move factors. Returns tacorder
	//		result code.
	//		PARAMS:	real[3]					location
	//				boolean					run
	//		RETURN: integer

	float* coordList = ABLi_popRealPtr();
	bool run = ABLi_popBoolean();

	if (s_ablArgGuard && !coordList) {
		abl_arg_guard_log("execOrderMoveTo", "coordList");
		ABLi_pushInteger(TACORDER_FAILURE);
		return;
	}

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long result = TACORDER_FAILURE;
	glm::vec3 location;
	location.x = coordList[0];
	location.y = coordList[1];
	location.z = coordList[2];
	
	unsigned long params = TACORDER_PARAM_NONE;
	if (run)
		params |= TACORDER_PARAM_RUN;

	result = CurWarrior->orderMoveToPoint(false, true, ORDER_ORIGIN_COMMANDER, location, -1, params);

	ABLi_pushInteger(result);
}

void execOrderMoveToObject (void) {

	//	MOVE TO OBJECT tactical order:
	//		Set tactical order to move to specified object, using the given
	//		movement parameters (stealth, etc.). Returns error code.
	//		PARAMS:	integer		contact id
	//				boolean		run
	//		RETURN: integer		error code

	unsigned long objectId = ABLi_popInteger();
	bool run = ABLi_popBoolean();

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long result = 1;
	GameObjectPtr object = nullptr;
	if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
		// We have a group.  Act accordingly.
		// Run through all objects fitting the group.
		result = 1;
		}
	else {
		object = getObject(objectId);
		if (object)
			result = CurWarrior->orderMoveToObject(false, true, ORDER_ORIGIN_COMMANDER, object, -1, -1, run);
	}

	ABLi_pushInteger(result);
}

void execOrderMoveToContact (void) {

	//	MOVE TO CONTACT tactical order:
	//		Set tactical order to move to specified contact, using the given
	//		movement parameters (stealth, etc.). Returns error code.
	//		PARAMS:	boolean		run
	//		RETURN: integer		error code

	bool run = ABLi_popBoolean();

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long result = TACORDER_FAILURE;
	if (CurContact) {
		result = CurWarrior->orderMoveToObject(false, true, ORDER_ORIGIN_COMMANDER, CurContact, -1, -1, run);
	}

	ABLi_pushInteger(result);
}

void execOrderPowerDown (void) {

	//	ORDER POWER DOWN function:
	//		Set tactical order to power down.
	//		Returns tacorder result	code.
	//		PARAMS:	NONE
	//		RETURN: integer

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	ABLi_pushInteger(CurWarrior->orderPowerDown(false, TacOrderOrigin));
}

void execOrderPowerUp (void) {

	//	ORDER POWER UP function:
	//		Set tactical order to power up.
	//		Returns tacorder result	code.
	//		PARAMS:	NONE
	//		RETURN: integer

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	ABLi_pushInteger(CurWarrior->orderPowerUp(false, TacOrderOrigin));
}

void execOrderAttackObject (void) {

	//	ORDER ATTACK OBJECT tactical order:
	//		Set tactical order to direct all weapons fire at the specified
	//		object. Returns an error code.
	//		PARAMS:	integer		object id
	//				integer		attack type (0 = none, 1 = destroy, 2 = disable)
	//				integer		method (0 = ranged, 1 = dfa, 2 = ramming)
	//				integer		range (0 = short, 1 = medium, 2 = long)
	//				integer		pursue (0 = False, 1 = True)
	//		RETURN: integer		error code

	unsigned long objectId = ABLi_popInteger();
	long attackType = ABLi_popInteger();
	long attackMethod = ABLi_popInteger();
	long attackRange = ABLi_popInteger();
	long pursue = ABLi_popInteger();

	long result = 1;
	// LG14: script ints are checked against each order enum's own domain (fire range starts at -4) before they reach the order.
	const bool paramsInDomain = enum_in_domain(AttackType{}, attackType) && enum_in_domain(AttackMethod{}, attackMethod) &&
		enum_in_domain(FireRangeType{}, attackRange);
	if (!paramsInDomain) {
		mc2::fmt::print_out("[ABL v1] event=order_rejected fn=orderAttackObject type={} method={} range={} WARNING out-of-domain param, order dropped\n",
			attackType, attackMethod, attackRange);
		result = TACORDER_FAILURE;
	}
	else if (!ABLi_getSkipOrder()) {
		unsigned long params = TACORDER_PARAM_NONE;
		if (pursue)
			params |= TACORDER_PARAM_PURSUE;

		GameObjectPtr object = nullptr;
		if ((objectId >= MIN_UNIT_PART_ID) && (objectId <= MAX_UNIT_PART_ID)) {
			// We have a group.  Act accordingly.
			// Run through all objects fitting the group.
			}
		else {
			if (objectId > 0)
				object = ObjectManager->findByPartId(objectId);
			result = CurWarrior->orderAttackObject(false, std::to_underlying(ORDER_ORIGIN_COMMANDER), object, attackType, attackMethod, attackRange, -1, -1, params);
		}
	}

	ABLi_pushInteger(result);
}

void execOrderAttackContact (void) {

	//	ORDER ATTACK CONTACT tactical order:
	//		Set tactical order to direct all weapons fire at the current
	//		contact. Returns an error code.
	//		PARAMS:	integer		attack type (0 = none, 1 = destroy, 2 = disable)
	//				integer		range (0 = short, 1 = medium, 2 = long)
	//				integer		method (0 = ranged, 1 = dfa, 2 = ramming)
	//				integer		pursue (0 = False, 1 = True)
	//		RETURN: integer		error code

	long attackType = ABLi_popInteger();
	long attackMethod = ABLi_popInteger();
	long attackRange = ABLi_popInteger();
	long pursue = ABLi_popInteger();

	long result = 1;
	if (!ABLi_getSkipOrder()) {
		unsigned long params = TACORDER_PARAM_NONE;
		if (pursue)
			params |= TACORDER_PARAM_PURSUE;
		result = -2;
		if (CurContact)
			result = CurWarrior->orderAttackObject(false, ORDER_ORIGIN_COMMANDER, CurContact, attackType, attackMethod, attackRange, -1, -1, params);
	}

	ABLi_pushInteger(result);
}

void execOrderWithdraw(void) {

	//Makes the object(s) passed in withdraw 
	//		PARAMS:	NONE
	//		Returns: integer (result)

	ABLi_pushInteger(1);
	if (!ABLi_getSkipOrder()) {
		glm::vec3 location;
		location = glm::vec3(0.0f);
		ABLi_pokeInteger(0);

		if (CurWarrior)
			CurWarrior->orderWithdraw(false, ORDER_ORIGIN_COMMANDER, location);
		else
			ABLi_pokeInteger(-2);
	}
}	

void execObjectInWithdrawal(void) {

	//Checks the object(s) passed in to see if they are withdrawing
	//		PARAMS:	integer
	//		Returns: integer (result)

	long objectId1 = ABLi_popInteger();

	long result = 1;
	GameObjectPtr object1 = nullptr;
	if ((objectId1 >= MIN_UNIT_PART_ID) && (objectId1 <= MAX_UNIT_PART_ID)) {
		// We have a group.  Act accordingly.
		// Run through all objects fitting the group.
		long numObjects = getMovers(objectId1, moverList);
		for (long i = 0; i < numObjects; i++) {
			if (!moverList[i]->isWithdrawing()) {
				result = 0;
				break;
			}
		}
		}
	else {
		object1 = getObject(objectId1);
		if (object1 && !object1->isWithdrawing())
			result = 0;			
	}
	
	ABLi_pushInteger(result);
}	

void execCoreMoveTo (void) {

	float* location = ABLi_popRealPtr();
	unsigned long params = static_cast<unsigned long>(ABLi_popInteger());

	if (s_ablArgGuard && !location) { abl_arg_guard_log("execCoreMoveTo", "location"); ABLi_pushInteger(0); return; }

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	if (isnan(location[0]) || isnan(location[1]))
	{
		STOP(("Move to order location is Not a Number in Brain %s.  Check patrol path array indices!",CurWarrior->getBrainString()));
	}

	long result = 0;
	if (CurWarrior) 
	{
		glm::vec3 loc(location[0], location[1], 0.0);
		result = CurWarrior->coreMoveTo(loc, params);
	}

	ABLi_pushInteger(result);
}

void execCoreMoveToObject (void) {

	long objectID = ABLi_popInteger();
	unsigned long params = static_cast<unsigned long>(ABLi_popInteger());

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	GameObjectPtr target = getObject(objectID);
	long result = 0;
	if (CurWarrior)
		result = CurWarrior->coreMoveToObject(target, params);

	ABLi_pushInteger(result);
}

void execCorePower (void) {

	bool up = ABLi_popBoolean();

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long result = 0;
	if (CurWarrior)
		result = CurWarrior->corePower(up);

	ABLi_pushInteger(result);
}

void execCorePowerPart (void) {

	//	newpower(partId, up) from a mission script (REAP3): power the mover with that part id up or down.
	//		PARAMS: integer partId, boolean up
	//		RETURN: integer. An unknown part id or non-mover is a logged no-op.

	long partId = ABLi_popInteger();
	bool up = ABLi_popBoolean();

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long result = 1;
	GameObjectPtr obj = getObject(partId);
	if (obj && obj->isMover() && static_cast<MoverPtr>(obj)->getPilot())
	{
		result = static_cast<MoverPtr>(obj)->getPilot()->corePower(up);
		MC2_DIAGFE(stderr, "[ABL_NEWPOWER_PART] partId=%ld up=%d result=%ld status=%ld\n", partId, up ? 1 : 0, result,static_cast<long>(static_cast<MoverPtr>(obj)->getStatus()));
	}
	else
		MC2_DIAGFE(stderr, "[ABL_NEWPOWER_PART] partId=%ld not a live mover, ignored\n", partId);

	ABLi_pushInteger(result);
}

void execCoreAttack (void) {

	long objectID = ABLi_popInteger();
	unsigned long params = static_cast<unsigned long>(ABLi_popInteger());

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	GameObjectPtr target = getObject(objectID);
	long result = 0;
	if (CurWarrior)
		result = CurWarrior->coreAttack(target, params);

	ABLi_pushInteger(result);
}

void execCoreCapture (void) {

	long objectID = ABLi_popInteger();
	unsigned long params = static_cast<unsigned long>(ABLi_popInteger());

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long targetID = 0;
	GameObjectPtr obj = getObject(objectID);
	if (CurWarrior && ((objectID == 0) || obj))
		targetID = CurWarrior->coreCapture((objectID == 0) ? nullptr : obj, params);

	ABLi_pushInteger(targetID);
}

void execCoreScan (void) {

	long objectID = ABLi_popInteger();
	unsigned long params = static_cast<unsigned long>(ABLi_popInteger());

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long targetID = 0;
	GameObjectPtr obj = getObject(objectID);
	if (CurWarrior && ((objectID == 0) || obj))
		targetID = CurWarrior->coreScan((objectID == 0) ? nullptr : obj, params);

	ABLi_pushInteger(targetID);
}

void execCoreControl (void) {

	long objectID = ABLi_popInteger();
	unsigned long params = static_cast<unsigned long>(ABLi_popInteger());

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long targetID = 0;
	GameObjectPtr obj = getObject(objectID);
	if (CurWarrior && ((objectID == 0) || obj))
		targetID = CurWarrior->coreControl((objectID == 0) ? nullptr : obj, params);

	ABLi_pushInteger(targetID);
}

void execCoreEject (void) {

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long result = 0;
	if (CurWarrior)
		result = CurWarrior->coreEject();

	ABLi_pushInteger(result);
}

//---------------------------------------------------------------------------
// Unit fight settings and orders (1173, code/script_fight.h). Each names its unit by part id and acts on that unit's pilot
// only, whoever's brain runs. A unit without a pilot (building, turret), an unknown id, or a multiplayer client gets the
// failure answer and nothing changes. The defaults are the stock fight.

static MechWarriorPtr unitPilot (long partId) {

	GameObjectPtr obj = getObject(partId);
	if (!obj || !obj->isMover())
		return nullptr;
	return static_cast<MoverPtr>(obj)->getPilot();
}

static bool unitFightAllowed (void) {

	return mc2::scriptfight::allowed(MPlayer != nullptr, MPlayer && MPlayer->isServer());
}

void execSetUnitAttackRate (void) {

	//	setunitattackrate(unit, percent): the share of its shots the unit takes, 0..100 (100 = stock).
	//		RETURN: integer		previous percent, -1 if nothing changed

	long partId = ABLi_popInteger();
	long rate = ABLi_popInteger();

	long result = -1;
	MechWarriorPtr pilot = unitPilot(partId);
	if (pilot && unitFightAllowed()) {
		auto& fight = pilot->scriptFightRef();
		result = fight.attackRate;
		fight.attackRate = mc2::scriptfight::clampRate(rate);
		if (fight.attackRate == 100)
			fight.shotCredit = 0;	// back to the stock fight
	}
	ABLi_pushInteger(result);
}

void execSetUnitGunnery (void) {

	//	setunitgunnery(unit, skill): the pilot's gunnery for this mission, 0..100. The career skill (skillRank) is untouched.
	//		RETURN: integer		previous gunnery, -1 if nothing changed

	long partId = ABLi_popInteger();
	long skill = ABLi_popInteger();

	long result = -1;
	MechWarriorPtr pilot = unitPilot(partId);
	if (pilot && unitFightAllowed()) {
		result = pilot->getSkill(MWS_GUNNERY);
		pilot->setSkill(MWS_GUNNERY, mc2::scriptfight::clampGunnery(skill));
	}
	ABLi_pushInteger(result);
}

void execSetUnitAutoTarget (void) {

	//	setunitautotarget(unit, on): false = the unit fires only under an attack order, never at a target it picked itself.
	//		RETURN: boolean		previous setting (TRUE when nothing changed)

	long partId = ABLi_popInteger();
	bool on = ABLi_popBoolean();

	bool result = true;
	MechWarriorPtr pilot = unitPilot(partId);
	if (pilot && unitFightAllowed()) {
		auto& fight = pilot->scriptFightRef();
		result = fight.autoTarget;
		fight.autoTarget = on;
	}
	ABLi_pushBoolean(result);
}

void execSetUnitAttackRadius (void) {

	//	setunitattackradius(unit, radius): the range at which the unit breaks off from a target it was not ordered to attack
	//	(setattackradius, for one named unit).
	//		RETURN: real		previous radius, -1.0 if nothing changed

	long partId = ABLi_popInteger();
	float radius = ABLi_popReal();

	float result = -1.0f;
	MechWarriorPtr pilot = unitPilot(partId);
	if (pilot && unitFightAllowed() && (radius >= 0.0f)) {
		result = pilot->getAttackRadius();
		pilot->setAttackRadius(radius);
	}
	ABLi_pushReal(result);
}

void execSetUnitPreferredTarget (void) {

	//	setunitpreferredtarget(unit, target, class): without an attack order the unit switches to `target` (part id, 0 = none)
	//	when it is an enemy in reach, else to its first attacker of object class `class` (as objectclass returns, -1 = none).
	//		RETURN: integer		0, or -1 if nothing changed (also for an unknown target id)

	long partId = ABLi_popInteger();
	long targetId = ABLi_popInteger();
	long objectClass = ABLi_popInteger();

	long result = -1;
	MechWarriorPtr pilot = unitPilot(partId);
	GameObjectPtr target = (targetId != 0) ? getObject(targetId) : nullptr;
	if (pilot && unitFightAllowed() && ((targetId == 0) || target) && (objectClass >= -1)) {
		auto& fight = pilot->scriptFightRef();
		fight.preferredWID = target ? static_cast<std::int32_t>(target->getWatchID()) : 0;
		fight.preferredClass = static_cast<std::int32_t>(objectClass);
		result = 0;
	}
	ABLi_pushInteger(result);
}

void execSetUnitSensorVisible (void) {

	//	setunitsensorvisible(unit, on): false = no sensor shows the unit (only sight does). Single player only.
	//		RETURN: boolean		previous setting (TRUE when nothing changed)

	long partId = ABLi_popInteger();
	bool on = ABLi_popBoolean();

	bool result = true;
	GameObjectPtr obj = getObject(partId);
	MechWarriorPtr pilot = unitPilot(partId);
	if (pilot && mc2::scriptfight::sensorAllowed(MPlayer != nullptr)) {
		result = obj->getFlag(OBJECT_FLAG_SENSOR);
		obj->setFlag(OBJECT_FLAG_SENSOR, on);
		pilot->scriptFightRef().sensorHidden = !on;
	}
	ABLi_pushBoolean(result);
}

void execOrderUnitTurnTo (void) {

	//	orderunitturnto(unit, heading): the unit turns on the spot to face `heading` degrees (the getRotation convention)
	//	and fires nothing until its next order. A mech stops turning once the heading is inside its fire arc.
	//		RETURN: integer		tacorder result, TACORDER_FAILURE if nothing changed

	long partId = ABLi_popInteger();
	float heading = ABLi_popReal();

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long result = TACORDER_FAILURE;
	GameObjectPtr obj = getObject(partId);
	MechWarriorPtr pilot = unitPilot(partId);
	if (pilot && unitFightAllowed()) {
		glm::vec3 facing(0.0f, -1.0f, 0.0f);	// GameObject::getRotationVector's rule
		Rotate(facing, -heading);
		glm::vec3 point = obj->getPosition() + facing * mc2::scriptfight::kTurnPointDistance;
		result = pilot->orderAttackPoint(false, ORDER_ORIGIN_COMMANDER, point, std::to_underlying(ATTACK_NONE),
			std::to_underlying(ATTACKMETHOD_RANGED), std::to_underlying(FIRERANGE_CURRENT), TACORDER_PARAM_NONE);
		pilot->scriptFightRef().faceOnly = true;
	}
	ABLi_pushInteger(result);
}

void execOrderUnitShootAt (void) {

	//	orderunitshootat(unit, point): the unit fires at the ground point from where it stands (no pursuit).
	//		PARAMS:	integer		unit part id
	//				real[3]		point
	//		RETURN: integer		tacorder result, TACORDER_FAILURE if nothing changed

	long partId = ABLi_popInteger();
	float* coordList = ABLi_popRealPtr();

	if (s_ablArgGuard && !coordList) {
		abl_arg_guard_log("execOrderUnitShootAt", "coordList");
		ABLi_pushInteger(TACORDER_FAILURE);
		return;
	}

	if (ABLi_getSkipOrder()) {
		ABLi_pushInteger(1);
		return;
	}

	long result = TACORDER_FAILURE;
	MechWarriorPtr pilot = unitPilot(partId);
	if (pilot && coordList && unitFightAllowed()) {
		glm::vec3 point(coordList[0], coordList[1], coordList[2]);
		pilot->scriptFightRef().faceOnly = false;
		result = pilot->orderAttackPoint(false, ORDER_ORIGIN_COMMANDER, point, std::to_underlying(ATTACK_TO_DESTROY),
			std::to_underlying(ATTACKMETHOD_RANGED), std::to_underlying(FIRERANGE_CURRENT), TACORDER_PARAM_NONE);
	}
	ABLi_pushInteger(result);
}
