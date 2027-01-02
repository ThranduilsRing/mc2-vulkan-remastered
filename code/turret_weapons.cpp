// Turret: fireWeapon, handleWeaponFire and the combat-log debug printers.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "turret_internal.h"


//---------------------------------------------------------------------------

// Combat log names of the hit locations, by MECH_ARMOR_LOCATION_ index.
constexpr const char* HitLocationNames[NUM_MECH_ARMOR_LOCATIONS] = {
	"head", "center torso", "left torso", "right torso", "left arm", "right arm", "left leg", "right leg",
	"rear center torso", "rear left torso", "rear right torso"
};
static_assert(HitLocationNames[NUM_MECH_ARMOR_LOCATIONS - 1] != nullptr, "every hit location needs a name");

static const char* hitLocationName (long location) {

	return((location > -1) ? HitLocationNames[location] : "none");
}

//---------------------------------------------------------------------------

void Turret::printFireWeaponDebugInfo (GameObjectPtr target, glm::vec3* targetPoint, long chance, long roll, WeaponShotInfo* shotInfo) {

	if (!CombatLog)
		return;

	if (roll < chance) {
		if (target) {
			char* targetName = target->getName();
			char s[1024];
			(*std::format_to_n(s, sizeof(s) - 1, "[{:.2f}] turret.fireWeapon HIT: ({:05d}){} @ ({:05d}){}", scenarioTime, mc2::fmt::as_i32(getPartId()), mc2::fmt::safe(getName()), mc2::fmt::as_i32(target->getPartId()), mc2::fmt::safe(targetName ? targetName : "unknown")).out = '\0');
			CombatLog->write(s);
			(*std::format_to_n(s, sizeof(s) - 1, "     chance = {:03d}, roll = {:03d}", mc2::fmt::as_i32(chance), mc2::fmt::as_i32(roll)).out = '\0');
			CombatLog->write(s);
			(*std::format_to_n(s, sizeof(s) - 1, "     weapon = ({:03d}){}, hitLocation = ({:d}){}, damage = {:.2f}, angle = {:.2f}",
				mc2::fmt::as_i32(shotInfo->masterId), mc2::fmt::safe(MasterComponent::masterList[shotInfo->masterId].getName()),
				mc2::fmt::as_i32(shotInfo->hitLocation), mc2::fmt::safe(hitLocationName(shotInfo->hitLocation)),
				shotInfo->damage,
				shotInfo->entryAngle).out = '\0');
			CombatLog->write(s);
			CombatLog->write(" ");
			}
		else if (targetPoint) {
		}
		}
	else {
		if (target) {
			char* targetName = target->getName();
			char s[1024];
			(*std::format_to_n(s, sizeof(s) - 1, "[{:.2f}] turret.fireWeapon MISS: ({:05d}){} @ ({:05d}){}", scenarioTime, mc2::fmt::as_i32(getPartId()), mc2::fmt::safe(getName()), mc2::fmt::as_i32(target->getPartId()), mc2::fmt::safe(targetName ? targetName : "unknown")).out = '\0');
			CombatLog->write(s);
			(*std::format_to_n(s, sizeof(s) - 1, "     chance = {:03d}, roll = {:03d}", mc2::fmt::as_i32(chance), mc2::fmt::as_i32(roll)).out = '\0');
			CombatLog->write(s);
			(*std::format_to_n(s, sizeof(s) - 1, "     weapon = ({:03d}){}, hitLocation = ({:d}){}, damage = {:.2f}, angle = {:.2f}",
				mc2::fmt::as_i32(shotInfo->masterId), mc2::fmt::safe(MasterComponent::masterList[shotInfo->masterId].getName()),
				mc2::fmt::as_i32(shotInfo->hitLocation), mc2::fmt::safe(hitLocationName(shotInfo->hitLocation)),
				shotInfo->damage,
				shotInfo->entryAngle).out = '\0');
			CombatLog->write(s);
			CombatLog->write(" ");
			}
		else if (targetPoint) {
		}
	}
}

//----------------------------------------------------------------------------

void Turret::printHandleWeaponHitDebugInfo (WeaponShotInfo* shotInfo) {

	if (!CombatLog)
		return;

	char s[1024];
	char statusStr[50];
	if (isDestroyed())
		(*std::format_to_n(statusStr, sizeof(statusStr) - 1, " DESTROYED:").out = '\0');
	//else if (Team::noPain[getTeamId()])
	//	sprintf(statusStr, " NO PAIN:");
	else
		(*std::format_to_n(statusStr, sizeof(statusStr) - 1, ":").out = '\0');
	(*std::format_to_n(s, sizeof(s) - 1, "[{:.2f}] turret.handleWeaponHit{} ({:05d}){} ", scenarioTime, mc2::fmt::safe(statusStr), mc2::fmt::as_i32(getPartId()), mc2::fmt::safe(getName())).out = '\0');
	CombatLog->write(s);
	GameObjectPtr attacker = ObjectManager->getByWatchID(shotInfo->attackerWID);
	if (attacker)
		(*std::format_to_n(s, sizeof(s) - 1, "     attacker = ({:05d}){}", mc2::fmt::as_i32(attacker->getPartId()), mc2::fmt::safe(attacker->getName())).out = '\0');
	else
		(*std::format_to_n(s, sizeof(s) - 1, "     attacker = ({:05d})<unknown WID>", mc2::fmt::as_i32(shotInfo->attackerWID)).out = '\0');
	CombatLog->write(s);
	(*std::format_to_n(s, sizeof(s) - 1, "     weapon = ({:03d}){}, hitLocation = ({:d}){}, damage = {:.2f}, angle = {:.2f}",
		mc2::fmt::as_i32(shotInfo->masterId), mc2::fmt::safe(MasterComponent::masterList[shotInfo->masterId].getName()),
		mc2::fmt::as_i32(shotInfo->hitLocation), mc2::fmt::safe(hitLocationName(shotInfo->hitLocation)),
		shotInfo->damage,
		shotInfo->entryAngle).out = '\0');
	CombatLog->write(s);
	CombatLog->write(" ");
}

//----------------------------------------------------------------------------

void Turret::fireWeapon (GameObjectPtr target, long weaponId) {

	if (!target)
		return;

	long weaponMasterId = (static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId];

	//--------------------------------------------
	// Check and make sure we have line of fire...
	bool canSeeTarget = false;
	currentWeaponNode = appearance->getWeaponNode(0);
	if (currentWeaponNode != -1) 
	{
		glm::vec3 pos = appearance->getWeaponNodePosition(currentWeaponNode);
		
		//Check if this is an indirect Fire weapon.
		bool indirectFireWeapon = false;
		
		//--------------------------------------------------------------------
		for (long i=0;i<20;i++)
		{
			if (Mover::IndirectFireWeapons[i] == (static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponId])
			{
				indirectFireWeapon = true;
				break;
			}
		}

		bool LOS = false;
		LOS = lineOfSight(target,getAppearRadius());
		if (!LOS && indirectFireWeapon)
			LOS = getTeam()->teamLineOfSight(target->getPosition(),target->getAppearRadius());
		
		canSeeTarget = LOS;
	}

	if (target && !canSeeTarget)
		return;
	
	float entryAngle = 0.0;
	long aimLocation = -1;
	if (target)
		entryAngle = target->relFacingTo(position);

	bool isStreakMissile = MasterComponent::masterList[weaponMasterId].getWeaponStreak();

	long range;
	long attackChance = calcAttackChance(target,&range,weaponId);
	if (attackChance == -1.0)
		return;
	appearance->setWeaponNodeUsed(currentWeaponNode);
		
	long hitRoll = RandomNumber(100);
	// OWNER-FB-1218: a missile rack rolls each missile on its own (rack-1 extra sim draws). The salvo is a hit when any missile hits;
	// the shot's roll is rewritten so the stock hit/miss branches below follow that outcome.
	const auto salvo = WeaponBolt::rollMissileSalvo(weaponMasterId, hitRoll, attackChance);
	if (salvo) hitRoll = salvo->hits > 0 ? 0 : (attackChance > 0 ? attackChance : 1);
	WeaponBolt::setSalvoPlan(salvo ? std::optional<long>(salvo->hits) : std::nullopt);
	
	long hitLocation = -2;

	MechWarriorPtr targetPilot = nullptr;
	if (target && target->isMover()) {
		targetPilot = (static_cast<MoverPtr>(target))->getPilot();
		mc2::pilot::withTargetPilot(targetPilot, [&](auto& pilot) {
			pilot.updateAttackerStatus(partId, scenarioTime);
		});
	}

	//-----------------------
	// Weapon must recycle...
	startWeaponRecycle(weaponId);
	
	if (hitRoll < attackChance) {
		//------------------------------------------------
		// Weapon fires, so record current scenarioTime...
		recordWeaponFireTime(weaponId);

		//------------
		// Attack hit.
		if (MasterComponent::masterList[weaponMasterId].getForm() == COMPONENT_FORM_WEAPON_MISSILE) {
			//---------------------------------------------------------
			// It's a missile weapon. We need to determine how many hit
			// (and missed) the target, and in how many clusters...
			long missileAmount = MasterComponent::masterList[weaponMasterId].getWeaponAmmoAmount();
			const long numMissiles = mc2::components::missilesPerHit(missileAmount, isStreakMissile);

			//-----------------------------------------------------------------------------
			// Is the missile short-range(SRM) or long-range(LRM)? SRMs are handled with
			// each missile spawning a separate damage calc. LRMs are clustered, 5 missiles
			// to a cluster (with the remainder a final, separate cluster), where each
			// cluster spawns a separate damage calc...

			// NO MORE CLUSTERS!

			//-----------------------------------------------
			// a MissileGen Object is ALL of the clusters.
			// Don't make a thousand of them or the game implodes!
			//numClusters = 1;
			unsigned char effectType = MasterComponent::masterList[weaponMasterId].getWeaponSpecialEffect();

			//----------------------------------------------------
			// Need to know which hotspot this comes from.
			// Also need to know which hotspot this is going to.
			unsigned long sourceHotSpot = currentWeaponNode;
			unsigned long targetHotSpot = 0;
			WeaponShotInfo curShotInfo;

			if (numMissiles > 0) {
				//-------------------------------------------------------------------
				// This code will mess up if the object is not a BULLET!!!!!!!!!!!
				WeaponBoltPtr weaponFX = ObjectManager->createWeaponBolt(effectType);

				if (target) {
					if (aimLocation == -1)
						hitLocation = target->calcHitLocation(this, weaponMasterId, ATTACKSOURCE_WEAPONFIRE, ATTACK_TO_DESTROY);
					if (target->getObjectClass() == BATTLEMECH && hitLocation >= 0 && hitLocation < MAX_MOVER_BODY_LOCATIONS)
						targetHotSpot = (static_cast<BattleMechPtr>(target))->body[hitLocation].hotSpotNumber;
					}
				else
					hitLocation = -1;
						
				Assert(hitLocation != -2, 0, " Turret.FireWeapon: Bad Hit Location ");
	
				//--------------------------------------
				curShotInfo.init(this->getWatchID(),
								 weaponMasterId,
								 numMissiles * MasterComponent::masterList[weaponMasterId].getWeaponDamage(),
								 hitLocation,
								 entryAngle);
				if (!weaponFX) {
					// No projectile to carry the salvo: the target takes the damage of the missiles that hit.
					if (salvo) curShotInfo.damage = curShotInfo.damage * static_cast<float>(salvo->hits) / static_cast<float>(salvo->rack);
					if (target && (!MPlayer || MPlayer->isServer()))
						target->handleWeaponHit(&curShotInfo, MPlayer != nullptr);
					return;
				}

				//-------------------------------------------------------------------------
				// If I'm in a multiplayer game and I'm the server, record this turret fire
				// so it may be broadcast to all clients...
				if (MPlayer && MPlayer->isServer()) {
					WeaponFireChunk chunk;
					chunk.init();
					if (target) {
						if (target->isMover())
							chunk.buildMoverTarget(target,
												   weaponId,
												   true,
												   entryAngle,
												   numMissiles,
												   hitLocation);
						else
							chunk.buildTerrainTarget(target,
													 weaponId,
													 true,
													 numMissiles);
						//GameObjectPtr tempObj = ObjectManager->findByPartId(chunk.targetId);
						chunk.pack(this);
						WeaponFireChunk chunk2;
						chunk2.init();
						chunk2.data = chunk.data;
						chunk2.unpack(this);
						if (!chunk.equalTo(&chunk2))
							Fatal(0, " Turret.fireWeapon: Bad WeaponFireChunk (save wfchunk.dbg file now) ");
						addWeaponFireChunk(CHUNK_SEND, &chunk);
						LogWeaponFireChunk(&chunk, this, target);
					}
				}

				if (target) {
					weaponFX->connect(this, target, &curShotInfo, sourceHotSpot, targetHotSpot);
					printFireWeaponDebugInfo(target, nullptr, attackChance, hitRoll, &curShotInfo);
				}
			}
		}
		else
		{
			//----------------------------------------------------
			// Non-missile weapon, so just one weapon hit spawn...
			// For now, always use a laser effect...
			if (target) 
			{
				if (aimLocation == -1)
					hitLocation = target->calcHitLocation(this, weaponMasterId, ATTACKSOURCE_WEAPONFIRE, ATTACK_TO_DESTROY);
			}
			else
				hitLocation = -1;
			Assert(hitLocation != -2, 0, " Turret.FireWeapon: Bad Hit Location 2 ");

			WeaponShotInfo shotInfo;
			shotInfo.init(this->getWatchID(),
						  weaponMasterId,
						  MasterComponent::masterList[weaponMasterId].getWeaponDamage(),
						  hitLocation,
						  entryAngle);

			//-------------------------------------------------------------------------
			// If I'm in a multiplayer game and I'm the server, record this turret fire
			// so it may be broadcast to all clients...
			if (MPlayer && MPlayer->isServer()) {
				WeaponFireChunk chunk;
				chunk.init();
				if (target) {
					if (target->isMover())
						chunk.buildMoverTarget(target,
											   weaponId,
											   true,
											   entryAngle,
											   0,
											   hitLocation);
					else
						chunk.buildTerrainTarget(target,
												 weaponId,
												 true,
												 0);
					//GameObjectPtr tempObj = ObjectManager->findByPartId(chunk.targetId);
					chunk.pack(this);
					WeaponFireChunk chunk2;
					chunk2.init();
					chunk2.data = chunk.data;
					chunk2.unpack(this);
					if (!chunk.equalTo(&chunk2))
						Fatal(0, " Turret.fireWeapon: Bad WeaponFireChunk (save wfchunk.dbg file now) ");
					addWeaponFireChunk(CHUNK_SEND, &chunk);
					LogWeaponFireChunk(&chunk, this, target);
				}
			}

			unsigned char effectType = MasterComponent::masterList[weaponMasterId].getWeaponSpecialEffect();
			WeaponBoltPtr weaponFX = ObjectManager->createWeaponBolt(effectType);
			if (!weaponFX) {
				if (target && (!MPlayer || MPlayer->isServer()))
					target->handleWeaponHit(&shotInfo, MPlayer != nullptr);
				return;
			}

			unsigned long sourceHotSpot = currentWeaponNode;
			unsigned long targetHotSpot = 0;

			if (target) {
				if (target->getObjectClass() == BATTLEMECH && hitLocation >= 0 && hitLocation < MAX_MOVER_BODY_LOCATIONS)
					targetHotSpot = (static_cast<BattleMechPtr>(target))->body[hitLocation].hotSpotNumber;
				weaponFX->connect(this, target, &shotInfo, sourceHotSpot, targetHotSpot);
				printFireWeaponDebugInfo(target, nullptr, attackChance, hitRoll, &shotInfo);
			}
		}
	}
	else
	{
		if (!isStreakMissile) 
		{
			//------------------------------------------------
			// Weapon fires, so record current scenarioTime...
			recordWeaponFireTime(weaponId);

			//----------------------------------------------------
			// Miss, so check for possible miss resolution here...
			if (MasterComponent::masterList[weaponMasterId].getForm() == COMPONENT_FORM_WEAPON_MISSILE)
			{
				//---------------------------------------------------------
				// It's a missile weapon. We need to determine how many hit
				// (and missed) the target, and in how many clusters...
				long missileAmount = MasterComponent::masterList[weaponMasterId].getWeaponAmmoAmount();
				const long numMissiles = mc2::components::missilesPerHit(missileAmount, false);

				//-----------------------------------------------------------------------------
				// Is the missile short-range(SRM) or long-range(LRM)? SRMs are handled with
				// each missile spawning a separate damage calc. LRMs are clustered, 5 missiles
				// to a cluster (with the remainder a final, separate cluster), where each
				// cluster spawns a separate damage calc...

				if (numMissiles > 0) 
				{
					//-----------------------------------------------
					// a MissileGen Object is ALL of the clusters.
					// Don't make a thousand of them or the game implodes!
					//numClusters = 1;
					unsigned char effectType = MasterComponent::masterList[weaponMasterId].getWeaponSpecialEffect();
	
					//-------------------------------------------------------------------
					// This code will mess up if the object is not a BULLET!!!!!!!!!!!
					WeaponBoltPtr weaponFX = ObjectManager->createWeaponBolt(effectType);
					if (!weaponFX)
						return;
	
					unsigned long sourceHotSpot = currentWeaponNode;
					WeaponShotInfo curShotInfo;
	
					curShotInfo.init(this->getWatchID(),
									 weaponMasterId,
									 numMissiles * MasterComponent::masterList[weaponMasterId].getWeaponDamage(),
									 -1,
									 entryAngle);
	
					//-------------------------------------------------------------------------------------------
					// If we missed, pick sights away from the target and check LOS to each one.  If all are
					// invisible, just hit the target with zero points of damage.
					float missRadius = target ? 25.0 : 5.0;

					glm::vec3 positionOffset = target->getPosition();
					positionOffset.x += missRadius;
					positionOffset.z = land->getTerrainElevation(positionOffset);

					bool canSeeHit = lineOfSight(positionOffset);

					if (!canSeeHit)
					{
						positionOffset.x -= (missRadius * 2.0f);
						positionOffset.z = land->getTerrainElevation(positionOffset);

						canSeeHit = lineOfSight(positionOffset); 

						if (!canSeeHit)
						{
							positionOffset.x += missRadius;
							positionOffset.y += missRadius;

							positionOffset.z = land->getTerrainElevation(positionOffset);

							canSeeHit = lineOfSight(positionOffset);

							if (!canSeeHit)
							{
								positionOffset.y -= (missRadius * 2.0f);
								positionOffset.z = land->getTerrainElevation(positionOffset);

								canSeeHit = lineOfSight(positionOffset);

								if (!canSeeHit)
								{
									//OK, no miss location is visible.  Hit the target with ZERO damage!!
									curShotInfo.init(this->getWatchID(),
													 weaponMasterId,
													 0.0f,
													 -1,
													 entryAngle);
								}
							}
						}
					}
		
					//-------------------------------------------------------------------------
					// If I'm in a multiplayer game and I'm the server, record this weapon fire
					// so it may be broadcast to all clients...
					if (MPlayer && MPlayer->isServer()) 
					{
						WeaponFireChunk chunk;
						chunk.init();
						chunk.buildLocationTarget(positionOffset, weaponId, FALSE, numMissiles);
						chunk.pack(this);
						WeaponFireChunk chunk2;
						chunk2.init();
						chunk2.data = chunk.data;
						chunk2.unpack(this);
						if (!chunk.equalTo(&chunk2))
							Fatal(0, " Turret.fireWeapon: Bad WeaponFireChunk (save wfchunk.dbg file now) ");
						addWeaponFireChunk(CHUNK_SEND, &chunk);
						LogWeaponFireChunk(&chunk, this, target);
					}

					// Miss point in LOS: full shot on the ground. All four out of sight: zero damage on the last candidate, never the target.
					weaponFX->connect(this,positionOffset,&curShotInfo,sourceHotSpot);

					printFireWeaponDebugInfo(target, &positionOffset, attackChance, hitRoll, &curShotInfo);
				}
			}
			else
			{
				//----------------------------------------------------
				// Non-missile weapon, so just one weapon hit spawn...
				// For now, always use a laser effect...
				WeaponShotInfo shotInfo;
				shotInfo.init(this->getWatchID(),
					weaponMasterId,
					MasterComponent::masterList[weaponMasterId].getWeaponDamage(),
					-1,
					entryAngle);

				unsigned char effectType = MasterComponent::masterList[weaponMasterId].getWeaponSpecialEffect();
				WeaponBoltPtr weaponFX = ObjectManager->createWeaponBolt(effectType);
				if (!weaponFX)
					return;

				//-------------------------------------------------------------------------------------------
				// If we missed, pick sights away from the target and check LOS to each one.  If all are
				// invisible, just hit the target with zero points of damage.
				float missRadius = target ? 25.0 : 5.0;

				glm::vec3 positionOffset = target->getPosition();
				positionOffset.x += missRadius;
				positionOffset.z = land->getTerrainElevation(positionOffset);

				bool canSeeHit = lineOfSight(positionOffset);

				if (!canSeeHit)
				{
					positionOffset.x -= (missRadius * 2.0f);
					positionOffset.z = land->getTerrainElevation(positionOffset);

					canSeeHit = lineOfSight(positionOffset); 

					if (!canSeeHit)
					{
						positionOffset.x += missRadius;
						positionOffset.y += missRadius;

						positionOffset.z = land->getTerrainElevation(positionOffset);

						canSeeHit = lineOfSight(positionOffset);

						if (!canSeeHit)
						{
							positionOffset.y -= (missRadius * 2.0f);
							positionOffset.z = land->getTerrainElevation(positionOffset);

							canSeeHit = lineOfSight(positionOffset);

							if (!canSeeHit)
							{
								//OK, no miss location is visible.  Hit the target with ZERO damage!!
								shotInfo.init(this->getWatchID(),
											 weaponMasterId,
											 0.0f,
											 -1,
											 entryAngle);
							}
						}
					}
				}
									
				//-------------------------------------------------------------------------
				// If I'm in a multiplayer game and I'm the server, record this weapon fire
				// so it may be broadcast to all clients...
				if (MPlayer && MPlayer->isServer()) {
					WeaponFireChunk chunk;
					chunk.init();
					chunk.buildLocationTarget(positionOffset, weaponId, FALSE, 0);
					chunk.pack(this);
					WeaponFireChunk chunk2;
					chunk2.init();
					chunk2.data = chunk.data;
					chunk2.unpack(this);
					if (!chunk.equalTo(&chunk2))
						Fatal(0, " Turret.fireWeapon: Bad WeaponFireChunk (save wfchunk.dbg file now) ");
					addWeaponFireChunk(CHUNK_SEND, &chunk);
					LogWeaponFireChunk(&chunk, this, target);
				}

				unsigned long sourceHotSpot = currentWeaponNode;

				if (canSeeHit)		//miss location is in LOS.  Hit the ground
					weaponFX->connect(this,positionOffset,&shotInfo,sourceHotSpot);
				else				//Miss location is NOT in LOS.  Hit Target with ZERO damage!!!
					weaponFX->connect(this,target,&shotInfo,sourceHotSpot);

				printFireWeaponDebugInfo(target, &positionOffset, attackChance, hitRoll, &shotInfo);
			}
		}
	}

	//-------------------------------------------------------------------
	// Trigger the WEAPON TARGET event. For now, this assumes the target
	// KNOWS we were targeting him. Of course, the target wouldn't always
	// be aware of this, would they?
	if (targetPilot)
		targetPilot->triggerAlarm(PILOT_ALARM_TARGET_OF_WEAPONFIRE, getWatchID());
}

//---------------------------------------------------------------------------

long Turret::handleWeaponFire (long weaponIndex,
							   GameObjectPtr target,
							   glm::vec3* targetPoint,
							   bool hit,
							   float entryAngle,
							   long numMissiles,
							   long hitLocation) {

	long weaponMasterId = (static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[weaponIndex];
	bool isStreakMissile = MasterComponent::masterList[weaponMasterId].getWeaponStreak();

	//-----------------------
	// Weapon must recycle...
	startWeaponRecycle(weaponIndex);

	WeaponBoltPtr weaponFX = nullptr;
	
	if (hit) {
		//------------
		// Attack hit.

		if (MasterComponent::masterList[weaponMasterId].getForm() == COMPONENT_FORM_WEAPON_MISSILE) {
			//-----------------------------------------------------------------------------
			// Is the missile short-range(SRM) or long-range(LRM)? SRMs are handled with
			// each missile spawning a separate damage calc. LRMs are clustered, 5 missiles
			// to a cluster (with the remainder a final, separate cluster), where each
			// cluster spawns a separate damage calc...

			//-----------------------------------------------
			// a MissileGen Object is ALL of the clusters.
			// Don't make a thousand of them or the game implodes!
			//numClusters = 1;
			unsigned char effectType = MasterComponent::masterList[weaponMasterId].getWeaponSpecialEffect();

			if (numMissiles > 0) {
				//-------------------------------------------------------------------
				// This code will mess up if the object is not a BULLET!!!!!!!!!!!
				weaponFX = ObjectManager->createWeaponBolt(effectType);

				Assert(hitLocation != -2, 0, " Turret.handleWeaponFire: Bad Hit Location ");
				unsigned long targetHotSpot = 0;
				if (target && (target->getObjectClass() == BATTLEMECH) && hitLocation >= 0 && hitLocation < MAX_MOVER_BODY_LOCATIONS)
					targetHotSpot = (static_cast<BattleMechPtr>(target))->body[hitLocation].hotSpotNumber;
	
				WeaponShotInfo curShotInfo;
				curShotInfo.init(this->getWatchID(),
								 weaponMasterId,
								 (numMissiles * MasterComponent::masterList[weaponMasterId].getWeaponDamage()),
								 hitLocation,
								 entryAngle);
				if (!weaponFX) {
					if (target && (!MPlayer || MPlayer->isServer()))
						target->handleWeaponHit(&curShotInfo, MPlayer != nullptr);
					return(NO_ERR);
				}
	
				if (target)
					weaponFX->connect(this, target, &curShotInfo, 0, targetHotSpot);
				else
					weaponFX->connect(this, *targetPoint, &curShotInfo);
			}
		}
		else
		{
			//----------------------------------------------------
			// Non-missile weapon, so just one weapon hit spawn...
			// For now, always use a laser effect...
			
			WeaponShotInfo shotInfo;
			shotInfo.init(this->getWatchID(),
						  weaponMasterId,
						  MasterComponent::masterList[weaponMasterId].getWeaponDamage(),
						  hitLocation,
						  entryAngle);

			unsigned char effectType = MasterComponent::masterList[weaponMasterId].getWeaponSpecialEffect();
			weaponFX = ObjectManager->createWeaponBolt(effectType);
			if (!weaponFX) {
				if (target && (!MPlayer || MPlayer->isServer()))
					target->handleWeaponHit(&shotInfo, MPlayer != nullptr);
				return(NO_ERR);
			}

			if (target) {
				unsigned long targetHotSpot = 0;
				if (target->getObjectClass() == BATTLEMECH && hitLocation >= 0 && hitLocation < MAX_MOVER_BODY_LOCATIONS)
					targetHotSpot = (static_cast<BattleMechPtr>(target))->body[hitLocation].hotSpotNumber;
				weaponFX->connect(this, target, &shotInfo, 0, targetHotSpot);
				}
			else {
				//--------------------------------
				// Hit the target point/terrain...
				weaponFX->connect(this, *targetPoint, &shotInfo);
			}
		}
	}
	else
	{
		if (!isStreakMissile) {

			//----------------------------------------------------
			// Miss, so check for possible miss resolution here...
			if (MasterComponent::masterList[weaponMasterId].getForm() == COMPONENT_FORM_WEAPON_MISSILE) {
				//-----------------------------------------------------------------------------
				// Is the missile short-range(SRM) or long-range(LRM)? SRMs are handled with
				// each missile spawning a separate damage calc. LRMs are clustered, 5 missiles
				// to a cluster (with the remainder a final, separate cluster), where each
				// cluster spawns a separate damage calc...

				if (numMissiles > 0) {
					//-----------------------------------------------
					// a MissileGen Object is ALL of the clusters.
					// Don't make a thousand of them or the game implodes!
					//numClusters = 1;
					unsigned char effectType = MasterComponent::masterList[weaponMasterId].getWeaponSpecialEffect();
	
					//-------------------------------------------------------------------
					// This code will mess up if the object is not a BULLET!!!!!!!!!!!
					weaponFX = ObjectManager->createWeaponBolt(effectType);
					if (!weaponFX)
						return(NO_ERR);
	
					WeaponShotInfo curShotInfo;
					curShotInfo.init(this->getWatchID(),
									 weaponMasterId,
									 numMissiles * MasterComponent::masterList[weaponMasterId].getWeaponDamage(),
									 -1,
									 entryAngle);
	
					//-------------------------------------------------------------------------------------------
					// If we missed, push the weapon target position away from the target by twice extent Radius
					float missRadius = target ? 25.0 : 5.0;
					glm::vec3 positionOffset;
					positionOffset.x = missRadius;
					positionOffset.y = missRadius;
					positionOffset.z = 0.0;
		
					//------------------------------------------------------------
					// This is OK because a miss can miss to any screen location
					// during network play and it is still valid.
					// NOT true: Stray shots could trigger mines!
					positionOffset.x = RandomNumber(positionOffset.x * 2) - positionOffset.x;
					positionOffset.y = RandomNumber(positionOffset.y * 2) - positionOffset.y;
					positionOffset.z = RandomNumber(positionOffset.z * 2) - positionOffset.z;
					positionOffset += (target ? target->getPosition() : *targetPoint);
	
					weaponFX->connect(this, positionOffset, &curShotInfo);
				}
			}
			else
			{
				//----------------------------------------------------
				// Non-missile weapon, so just one weapon hit spawn...
				// For now, always use a laser effect...
				WeaponShotInfo shotInfo;
				shotInfo.init(this->getWatchID(),
					weaponMasterId,
					MasterComponent::masterList[weaponMasterId].getWeaponDamage(),
					-1,
					entryAngle);

				unsigned char effectType = MasterComponent::masterList[weaponMasterId].getWeaponSpecialEffect();
				weaponFX = ObjectManager->createWeaponBolt(effectType);
				if (!weaponFX)
					return(NO_ERR);

				//-------------------------------------------------------------------------------------------
				// If we missed, push the weapon target position away from the target by twice extent Radius
				float missRadius = target ? 25.0 : 5.0;
				glm::vec3 positionOffset;
				positionOffset.x = missRadius;
				positionOffset.y = missRadius;
				positionOffset.z = 0.0;
		
				positionOffset.x = RandomNumber(positionOffset.x * 2) - positionOffset.x;
				positionOffset.y = RandomNumber(positionOffset.y * 2) - positionOffset.y;
				positionOffset.z = RandomNumber(positionOffset.z * 2) - positionOffset.z;
				positionOffset += (target ? target->getPosition() : *targetPoint);

				weaponFX->connect(this, positionOffset, &shotInfo);
			}
		}
	}

	//-------------------------------------------------------------------
	// Trigger the WEAPON TARGET event. For now, this assumes the target
	// KNOWS we were targeting him. Of course, the target wouldn't always
	// be aware of this, would they?
	MechWarriorPtr targetPilot = nullptr;
	if (target && target->isMover()) {
		targetPilot = (static_cast<MoverPtr>(target))->getPilot();
		mc2::pilot::withTargetPilot(targetPilot, [&](auto& pilot) {
			pilot.updateAttackerStatus(partId, scenarioTime);
			pilot.triggerAlarm(PILOT_ALARM_TARGET_OF_WEAPONFIRE, getWatchID());
		});
	}

	return(NO_ERR);
}
