// Turret: the per-frame update and animation, relative facing, weapon readiness and attack chance, the weapon fire chunk queue and the hot-spot positions.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "turret_internal.h"

constexpr float MAX_TURRET_PITCH = -45.0f;

 
//---------------------------------------------------------------------------
long Turret::updateAnimations (void)
{
	long canFire = 0;
	
	//---------------------------------------------
	// Animate the turret popping up!
	long animState = appearance->getCurrentGestureId();
	if (getAwake() && targetWID)
	{
		switch (animState)
		{
			case -1:		//NOT UPDATED YET. SWITCH TO ZERO
				if (!appearance->getInTransition())
				{
					appearance->setGesture(0);
				}
				break;
					
			case 2:			//Just Animating.  Do NOTHING!
					canFire = 1;
				break;
					
			case 0:			//Not triggered yet.  Switch to 1
				appearance->setGesture(1);
				break;
				
			case 1:			//triggered, when fully open switch to 2
				if (!appearance->getInTransition())
				{
					appearance->setGesture(2);
					canFire = 1;
				}
				break;
					
			case 3:			//Closing.  Wait until closed and then switch to 1.
				if (!appearance->getInTransition())
				{
					appearance->setGesture(1);
				}
				break;
			}
		}
	else if (!getAwake() || !targetWID)
	{
		switch (animState)
		{
			case -1:		//NOT UPDATED YET. SWITCH TO ZERO
				if (!appearance->getInTransition())
				{
					appearance->setGesture(0);
				}
				break;
				
			case 2:			//Just Animating.  Wait until one loop done, then trigger closing
				appearance->setGesture(3);
				break;
				
			case 0:			//Not triggered yet.  DO NOTHING!
				break;
				
			case 1:			//triggered, when fully open switch to 3 to close it.
				if (!appearance->getInTransition())
				{
					appearance->setGesture(3);
				}
				break;
				
			case 3:		//Closing to closed.  When Closed, DO NOTHING
				if (!appearance->getInTransition())
				{
					appearance->setGesture(0);
				}
				break;		
		}
	}
	
	return canFire;
}
	
//---------------------------------------------------------------------------

long Turret::update (void)
{
	if (getFlag(OBJECT_FLAG_JUSTCREATED)) 
	{
		setFlag(OBJECT_FLAG_JUSTCREATED, false);

		//Since we are idling, pick a new random position to point to.
		if (RollDice(50))
			idlePosition.x = position.x + RandomNumber(500);
		else
			idlePosition.x = position.x - RandomNumber(500);
	   
		if (RollDice(50))
			idlePosition.y = position.y + RandomNumber(500);
		else
			idlePosition.y = position.y - RandomNumber(500);
		   
		idlePosition.z = position.z;
		oldPosition = idlePosition;

		//-----------------------------------------------------
		// Check if ParentId is NOT 0xffffffff.
		// if not, find parent in ObjMgr and get its pointer.
		if ((parentId != 0xffffffff) && (parentId != 0))
		{
			if (auto* parentObject = ObjectManager->findByCellPosition((parentId>>16),(parentId & 0x0000ffff)))
			{
				parent = parentObject->getWatchID();
				parentObject->setFlag(OBJECT_FLAG_CAPTURABLE, true);
			}
			else
			{
				parent = 0;
				parentId = 0xffffffff;
			}
		}
		threatRating = static_cast<short>((static_cast<TurretType*>(getObjectType()))->punch);
		calcFireRanges();
	}

	//--------------------------------------
	// Turret is Dead.  React Appropriately
	// Just do not call any of the fire routines
	if (getFlag(OBJECT_FLAG_DESTROYED)) 
	{
		setFlag(OBJECT_FLAG_TANGIBLE, false);
			
		if (pointLight)
		{
            mc2::tick::releaseLight(pointLight, eye, lightId);
		}

		appearance->setObjectParameters(position, rotation, TacticalOverview::maskWorldBars(drawFlags), teamId,Team::getRelation(teamId, Team::home->getId()));
		appearance->setMoverParameters(turretRotation,0.0f,0.0f);
		if (appearance)
		{
			// Bounds, visibility and the visible stamp are presentation work for a simulation-owned appearance.
			if (!appearance->simulationOwned())
			{
				appearance->recalcBounds();
				appearance->setInView(true);
				windowsVisible = turn;
			}
			appearance->update();
			didReveal = true;
		}
		
		return(true);	//NEVER RETURN ANYTHING BUT TRUE!!!!!!!!!!!!!!!!
	}

	// Neutral / environmental turrets have teamId == -1 which would index
	// turretsEnabled[-1] (global-buffer-overflow on ASan; reads whatever
	// the adjacent global holds on normal builds -- observable as neutral
	// turrets occasionally failing to engage). Guard with an explicit
	// non-negative check. Caught by finding #4 in docs/asan-follow-ups.md.
	const long tid = getTeamId();
	if (tid < 0 || tid >= MAX_TEAMS || !turretsEnabled[tid]) {
		targetWID = 0;
	}

	//--------------------------------------
	// In case the target has been purged...
	if (targetWID && !ObjectManager->getByWatchID(targetWID))
		targetWID = 0;

	float ourExtentRadius = getExtentRadius();
	if (targetWID && (!MPlayer || MPlayer->isServer())) 
	{
		GameObjectPtr attackTarget = ObjectManager->getByWatchID(targetWID);
		if (attackTarget)
		{
			glm::vec3 targetRangeV3;
			targetRangeV3 = attackTarget->getPosition() - position;
			float targetRange = targetRangeV3.x * targetRangeV3.x + targetRangeV3.y * targetRangeV3.y;				//().magnitude();
			if (attackTarget->isDisabled() || 
				attackTarget->isDestroyed() || 
				GameObject::isFriendly(attackTarget) ||
				(targetRange > (ourExtentRadius * ourExtentRadius)))
				targetWID = 0;
		}
		else
			targetWID = 0;
	}

	bool active = getAwake();
	GameObjectPtr parentObj = parent ? ObjectManager->getByWatchID(parent) : nullptr;

	//-----------------------------------------------------------------------------------
	// Old linkage code set awake in ABL.  MUST still support this and new linkage code!
	if (active && parentObj && 
		(parentObj->isDestroyed() || 
		 parentObj->isDisabled() || 
		 !parentObj->getAwake()))
	{

		ObjectType* parentClass = parentObj->getObjectType();
		if ( active ) // play this sound regardless of wether its a turret control or generator
		{
			soundSystem->playBettySample( BETTY_GENERATOR_DESTROYED );
		}
		active = false;
		setAwake(false);
		
		appearance->startActivity(TURRET_POWER_DOWN_EFFECT,false);
	}

	//-----------------------------------------------------------------
	// Must also check if parent alive and on same side now internally
	if (active && parentObj && 
		!parentObj->isDestroyed() && 
		!parentObj->isDisabled() && 
		(parentObj->getTeamId() != getTeamId()))
	{
		// if building recaptured play a sound
		if ((parentObj->getTeamId() != Team::home->getId()) && (turn > 5) && (getTeamId() != -1))
			soundSystem->playBettySample(BETTY_BUILDING_RECAPTURED);

		if (parentObj->getTeam())
			setTeamId(parentObj->getTeam()->getId(),false);
	}

	if ( parentObj && 
		 (!parentObj->isDisabled()) && 
		 parentObj->getTargeted() )
	{
		setTargeted( true );
	}

	float turretFacing = 0.0f;
	float turretTurnRate = 0.0;
	if (active && targetWID) 
	{
		GameObjectPtr target = ObjectManager->getByWatchID(targetWID);
		//----------------------------------
		// Rotate Turret to point at target
		if (target)
			turretFacing = relFacingTo(target->getPosition());

		//--------------------------------------------------------------------
		// Complicated, but let me 'splain.  No there is too much legacy code.
		// Let me sum up.  We need to know what direction to rotate the turret.
		// That direction is the shortest distance between where we are and 
		// where we are going.  For the record, WE HAVE NEVER DONE THIS CORRECTLY!
		if ((turretFacing < -10.0) || (turretFacing > 10.0)) {
			//-----------------------------------------------
			// We can and will shift facing to destination...
			float maxRate = (static_cast<TurretTypePtr>(getObjectType()))->turretYawRate;
			if (turretFacing < 0.0)
			{
				turretTurnRate = maxRate*frameLength;
				turretTurnRate = std::min(turretTurnRate, fabs(turretFacing));
			}
			else
			{
				turretTurnRate = -maxRate*frameLength;
				turretTurnRate = std::max(turretTurnRate, -turretFacing);
			}
			
			setFlag(OBJECT_FLAG_FACING_TARGET,false);
		}
		else
		{
			setFlag(OBJECT_FLAG_FACING_TARGET,true);
		}
		
		turretRotation += turretTurnRate;
	}
	else if (active && !targetWID) 
	{
		//---------------------------------------------------------------
		// Create an Idle animation here for the turrets and Spotlights.
		// Just slowly rotate turret for now.
		turretFacing = relFacingTo(idlePosition);
		
		if ((turretFacing < -10.0) || (turretFacing > 10.0)) {
			//-----------------------------------------------
			// We can and will shift facing to destination...
			float maxRate = (static_cast<TurretTypePtr>(getObjectType()))->turretYawRate;
			if (turretFacing < 0.0)
			{
				turretTurnRate = maxRate*frameLength;
				turretTurnRate = std::min(turretTurnRate, fabs(turretFacing));
			}
			else
			{
				turretTurnRate = -maxRate*frameLength;
				turretTurnRate = std::max(turretTurnRate, -turretFacing);
			}

			setFlag(OBJECT_FLAG_FACING_TARGET,false);
		}
		else
		{
			setFlag(OBJECT_FLAG_FACING_TARGET,true);
			
			idleWait += frameLength;
			if (idleWait > 10.0f)
			{
				//Since we are idling, pick a new random position to point to.
				if (RollDice(50))
					idlePosition.x = position.x + RandomNumber(ourExtentRadius);
				else
					idlePosition.x = position.x - RandomNumber(ourExtentRadius);
				
				if (RollDice(50))
					idlePosition.y = position.y + RandomNumber(ourExtentRadius);
				else
					idlePosition.y = position.y - RandomNumber(ourExtentRadius);
					
				idlePosition.z = position.z;
				
				idleWait = 0.0f;
			}
 		}
		
		turretRotation += turretTurnRate;
	}
	else if (!active && !getFlag(OBJECT_FLAG_VEHICLE_APPR)) 
	{
	}

	if (turretRotation > 360.0f)
		turretRotation -= 360.0f;
			
	if (turretRotation < -360.0f)
		turretRotation += 360.0f;
	
	glm::vec3 distance;
	distance = oldPosition - position;
	float spotDistance = glm::length(distance);
	
	float turretPitch = 0.0f;
	
	if ((static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[0] == -1)
	{
		turretPitch = (1.0f - (spotDistance / (ourExtentRadius))) * MAX_TURRET_PITCH;
		turretPitch = std::min(turretPitch, 0.0f);
	}

	//--------------------------------------------------------------------------
	// Make the turrets sad if their parent was destroyed, disabled or asleep.
	if (!active)
	{
		turretPitch = -35.0f;
	}
	
	//-------------------------------------------
	// Handle power out.
	// Parent is down OR we are destroyed.
	if (!active || (getStatus() == OBJECT_STATUS_DESTROYED))
		appearance->setLightsOut(true);
		
 	appearance->setObjectParameters(position, rotation, TacticalOverview::maskWorldBars(drawFlags), teamId,Team::getRelation(teamId, Team::home->getId()));
	appearance->setMoverParameters(turretRotation,turretPitch,0.0f);
	bool inView = false;
	long canFire = updateAnimations();

	if (appearance)
	{
		appearance->setInView(true);
		appearance->update();
		windowsVisible = turn;
		didReveal = true;
	}

	if ((static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[0] == -1)
	{
		//----------------------------------------------
		// Must move light if spotlight is MOVING!
		// Find Direction of movement subtracting target or idle position from oldPosition.
		// find distance from that vector.
		// move distance proportional to rotation this frame divided by rotation left to hit target.
		// Store newly derived position as oldPosition.
		if (turretTurnRate == 0.0f)
		{
			//We are on Target.  Light is at same position as thing we are illuminating.
			GameObjectPtr target = ObjectManager->getByWatchID(targetWID);
			if (target)
				oldPosition = target->getPosition();
			else if (idleWait != 0.0f)
				oldPosition = idlePosition;
				
			oldPosition.z = position.z;
		}
		else
		{
			glm::vec3 Dir;
			GameObjectPtr target = ObjectManager->getByWatchID(targetWID);
			if (target)
			{
				Dir = target->getPosition() - oldPosition;
				float dist = glm::length(Dir);
				if (dist > Stuff::SMALL)
				{
					Dir = glm::normalize(Dir);
					dist *= fabs(turretTurnRate) / fabs(turretFacing);
				
					Dir *= dist;
					oldPosition += Dir;
				}
				else
					oldPosition = target->getPosition();
			}
			else
			{
				Dir = idlePosition - oldPosition;
				float dist = glm::length(Dir);
				if (dist > Stuff::SMALL)
				{
					Dir = glm::normalize(Dir);
					dist *= fabs(turretTurnRate) / fabs(turretFacing);
					
					Dir *= dist;
					oldPosition += Dir;
				}
				else
					oldPosition = idlePosition;
			}
		}
	
	}

	setFlag(OBJECT_FLAG_CAN_FIRE, true);

	for (long i=0;i<MAX_TURRET_WEAPONS;i++)
	{
		if (!getFlag(OBJECT_FLAG_DESTROYED) && targetWID && isWeaponReady(i) && active && canFire)
		{
			GameObjectPtr target = ObjectManager->getByWatchID(targetWID);
			if (target && (!MPlayer || MPlayer->isServer()))
				fireWeapon(target,i);
		}
	}
	
	if (numWeaponFireChunks[CHUNK_RECEIVE] > 0)
		updateWeaponFireChunks(CHUNK_RECEIVE);

	return(1);
}

//---------------------------------------------------------------------------

float Turret::relFacingTo (glm::vec3 goal, long bodyLocation) 
{
	glm::vec3 facingVec;
	facingVec.x = 0.0f;
	facingVec.y = -1.0f;
	facingVec.z = 0.0f;
	Rotate(facingVec, -turretRotation);

	glm::vec3 goalVec;
	goalVec = goal - position;

	float angle = angle_from(facingVec, goalVec);

	//--------------------------------
	// Get sign of relative angle.
	float z = (facingVec.x * goalVec.y) - (facingVec.y * goalVec.x);
	if (z > 0.0f)
		angle = -angle;
	
	return(angle);
}

//---------------------------------------------------------------------------

bool Turret::isWeaponReady (long weaponId) 
{
	if ((static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId] == -1)
		return false;
 
	if ((readyTime[weaponId] > scenarioTime) || !getFlag(OBJECT_FLAG_CAN_FIRE) || !getFlag(OBJECT_FLAG_FACING_TARGET))
		return(false);
		
	return(true);
}

//---------------------------------------------------------------------------

bool Turret::isWeaponMissile (long weaponId) 
{
	if (weaponId < 0 || weaponId >= MAX_TURRET_WEAPONS)
		return false;
	if ((static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId] == -1)
		return false;
		
	return(MasterComponent::masterList[(static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId]].getForm() == COMPONENT_FORM_WEAPON_MISSILE);
}

//---------------------------------------------------------------------------

bool Turret::isWeaponStreak (long weaponId) 
{
	if (weaponId < 0 || weaponId >= MAX_TURRET_WEAPONS)
		return false;
	if ((static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId] == -1)
		return false;
		
	return(MasterComponent::masterList[(static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId]].getWeaponStreak());
}

//---------------------------------------------------------------------------

float Turret::calcAttackChance (GameObjectPtr target, long* range, long weaponId) 
{
	if ((static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId] == -1)
		return 0.0f;
		
	//-------------------------------------------------------------
	// First, let's find out what kind of object we're targeting...
	glm::vec3 targetPosition(0.0f,0.0f,0.0f);
	BattleMechPtr mech = nullptr;
	GroundVehiclePtr vehicle = nullptr;
	
 	if (target) 
	{
		long targetObjectClass = target->getObjectClass();
		switch (targetObjectClass) 
		{
			case BATTLEMECH:
				mech = static_cast<BattleMechPtr>(target);
				break;
			case GROUNDVEHICLE:
				vehicle = static_cast<GroundVehiclePtr>(target);
				break;
		}
		
		targetPosition = target->getPosition();
	}
	
	// GameRules PilotSkillWeight: turrets have their own skill term (100 = unchanged).
	float attackChance = called_shot::weightSkill((static_cast<TurretTypePtr>(getObjectType()))->pilotSkill, mc2::rules::current().pilotSkillWeight);
	//----------------------
	// General fire range...
	float distanceToTarget = distanceFrom(targetPosition);
	if (range) 
	{
		if (distanceToTarget <= WeaponRange[FIRERANGE_SHORT])
			*range = FIRERANGE_SHORT;		
		else if (distanceToTarget <= WeaponRange[FIRERANGE_MEDIUM])
			*range = FIRERANGE_MEDIUM;
		else
			*range = FIRERANGE_LONG;
	}
	
	//----------------------
	// Range (Per Weapon)...
	long weaponMasterId = (static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId];
	float weaponMinRange, weaponMaxRange;
	weaponRangeWindow(weaponMasterId, weaponMinRange, weaponMaxRange);

	if (distanceToTarget <= weaponMinRange)
		return(-1.0);
	else if (distanceToTarget > weaponMaxRange)
		return(-1.0);

	//-------------------
	// Target movement...
	if (target) 
	{
		glm::vec3 targetVelocity;
		targetVelocity = target->getVelocity();
		float targetSpeed = targetVelocity.x * targetVelocity.x + targetVelocity.y * targetVelocity.y;
		if (targetSpeed == 0.0)
			attackChance += 50.0;
	}
	
	//Mech specialist modifiers
	if (mech && mech->getPilot())
	{
		if ((mech->tonnage < 40) && mech->getPilot()->isLightMechSpecialist())
			attackChance -= 30.0f;
		else if ((mech->tonnage >= 40) && (mech->tonnage < 60) && mech->getPilot()->isMediumMechSpecialist())
			attackChance -= 20.0f;
		else if ((mech->tonnage >= 60) && (mech->tonnage < 80) && mech->getPilot()->isHevayMechSpecialist())
			attackChance -= 10.0f;
		else if ((mech->tonnage >= 80) && (mech->tonnage <= 100) && mech->getPilot()->isAssaultMechSpecialist())
			attackChance -= 10.0f;
			
		attackChance = std::max(attackChance, 5.0f);
	}
 	
	return(attackChance);
}

//------------------------------------------------------------------------------------------

void Turret::recordWeaponFireTime (long weaponId) {

	lastFireTime[weaponId] = scenarioTime;
}

//------------------------------------------------------------------------------------------

void Turret::startWeaponRecycle (long weaponId) 
{
	readyTime[weaponId] = scenarioTime + MasterComponent::masterList[(static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId]].getWeaponRecycleTime();
}

//---------------------------------------------------------------------------

long Turret::clearWeaponFireChunks (long which) {

	long numChunks = numWeaponFireChunks[which];
	numWeaponFireChunks[which] = 0;
	return(numChunks);
}

//---------------------------------------------------------------------------

long Turret::addWeaponFireChunk (long which, WeaponFireChunkPtr chunk) {

	if (numWeaponFireChunks[which] == MAX_TURRET_WEAPONFIRE_CHUNKS)
		Fatal(0, " Turret::addWeaponFireChunk--Too many weaponfire chunks ");

	chunk->pack(this);
	weaponFireChunks[which][numWeaponFireChunks[which]++] = chunk->data;
	return(numWeaponFireChunks[which]);
}

//---------------------------------------------------------------------------

long Turret::addWeaponFireChunks (long which, unsigned long* packedChunkBuffer, long numChunks) {

	if ((numWeaponFireChunks[which] + numChunks) >= MAX_TURRET_WEAPONFIRE_CHUNKS)
		Fatal(0, " Turret::addWeaponFireChunks--Too many weaponfire chunks ");

#if 0
	memcpy(&weaponFireChunks[which][numWeaponFireChunks[which]], packedChunkBuffer, 4 * numChunks);
	numWeaponFireChunks[which] += numChunks;
#else
	for (long i = 0; i < numChunks; i++) {
		weaponFireChunks[which][numWeaponFireChunks[which]++] = packedChunkBuffer[i];
		//---------------
		// FOR TESTING...
		WeaponFireChunk chunk;
		chunk.init();
		chunk.data = packedChunkBuffer[i];
		chunk.unpack(this);
	}
#endif
	return(numWeaponFireChunks[which]);
}

//---------------------------------------------------------------------------

long Turret::grabWeaponFireChunks (long which, unsigned long* packedChunkBuffer) {

	if (numWeaponFireChunks[which] > 0)
		for (long i = 0; i < numWeaponFireChunks[which]; i++)
			packedChunkBuffer[i] = weaponFireChunks[which][i];
		//memcpy(packedChunkBuffer, weaponFireChunks[which], 4 * numWeaponFireChunks[which]);
	return(numWeaponFireChunks[which]);
}

//---------------------------------------------------------------------------

long Turret::updateWeaponFireChunks (long which) 
{
	for (long i = 0; i < numWeaponFireChunks[which]; i++) 
	{
		WeaponFireChunk chunk;
		chunk.init();
		chunk.data = weaponFireChunks[which][i];
		chunk.unpack(this);

		static float entryQuadTable[4] = {0.0, 180.0, -90.0, 90.0};

		if (chunk.targetType == 0) 
		{
			GameObjectPtr target = static_cast<GameObjectPtr>(MPlayer->moverRoster[chunk.targetId]);
			//----------------------------------------------------------------------------
			// Mover targets could be NULL now, since we free them when they're destroyed.
			if (target) 
				handleWeaponFire(chunk.weaponIndex,
							 target,
							 nullptr,
							 chunk.hit,
							 entryQuadTable[chunk.entryAngle],
							 chunk.numMissiles,
							 chunk.hitLocation);
		}
		else if (chunk.targetType == 1) 
		{
			GameObjectPtr target = ObjectManager->findByPartId(chunk.targetId);
			if (target == nullptr) 
			{
				DebugWeaponFireChunk (&chunk, nullptr, this);
				Assert(FALSE, 0, " Turret.updateWeaponFireChunks: NULL Terrain Target (save wfchunk.dbg file) ");
				continue;
			}
			handleWeaponFire(chunk.weaponIndex,
							 target,
							 nullptr,
							 chunk.hit,
							 entryQuadTable[chunk.entryAngle],
							 chunk.numMissiles,
							 chunk.hitLocation);
		}
		else if (chunk.targetType == 2) 
		{
			GameObjectPtr target = ObjectManager->findByPartId(chunk.targetId);
			if (target == nullptr) 
			{
				DebugWeaponFireChunk (&chunk, nullptr, this);
				Assert(FALSE, 0, " Turret.updateWeaponFireChunks: NULL Special Target (save wfchunk.dbg file) ");
				continue;
			}
			handleWeaponFire(chunk.weaponIndex,
							 target,
							 nullptr,
							 chunk.hit,
							 entryQuadTable[chunk.entryAngle],
							 chunk.numMissiles,
							 chunk.hitLocation);
		}
		else if (chunk.targetType == 3) 
		{
			glm::vec3 targetPoint;
			targetPoint.x = static_cast<float>(chunk.targetCell[1]) * Terrain::worldUnitsPerCell + Terrain::worldUnitsPerCell / 2 - Terrain::worldUnitsMapSide / 2;
			targetPoint.y = (Terrain::worldUnitsMapSide / 2) - (static_cast<float>(chunk.targetCell[0]) * Terrain::worldUnitsPerCell) - Terrain::worldUnitsPerCell / 2;
			targetPoint.z = static_cast<float>(0);
			handleWeaponFire(chunk.weaponIndex, nullptr, &targetPoint, chunk.hit, 0.0, 0, 0);
		}
		else
			Fatal(0, " Mover.updateWeaponFireChunk: bad targetType ");
	}

	numWeaponFireChunks[which] = 0;

	return(NO_ERR);
}

//---------------------------------------------------------------------------

glm::vec3 Turret::getPositionFromHS (long nodeId) 
{
	//-----------------------------------------------------
	// Need to get this working with SITE code when done!
	if (nodeId >= 0)
		return appearance->getWeaponNodePosition(nodeId);
	glm::vec3 nodePos = appearance->getHitNode();
	if (mc2::math::closeEnough(nodePos, position))
		nodePos = appearance->getWeaponNodePosition(0);

	return(nodePos);
}

//---------------------------------------------------------------------------
glm::vec3 Turret::getLOSPosition (void)
{
	glm::vec3 nodePos = appearance->getWeaponNodePosition(0);
	glm::vec3 losPos = position;
	losPos.z = nodePos.z;
	return(losPos);
}
