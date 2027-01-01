#include "game_rules.h"
// WeaponBolt: the per-frame bolt update (flight, impact, direct-fire modes) and its speed/straight-fire gates.
// Declared in the class headers; shared names in weaponbolt_internal.h.
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include "../mclib/texture_assets.h"
#include "weaponbolt_internal.h"
#include "weaponbolt_point.h"
#include "appearance_rng.h"
#include "sim_trace.h"
#include "mc2fmt.h"
#include "../RenderCore/axis_convert.h"
#include "Gates/gate.h"
#include "impact_presentation.h"
#include "missile_presentation.h"
#include "diagnostic_trace.h"
#include "tick_commit.h"
#include "missile_light_policy.h"
#include "fx_packet_derive.h"
#include "missile_model_core.h"
#include "pilot_drive.h"
#include "carnage.h"

//---------------------------------------------------------------------------
// PPC de-curve + direct-fire speed (env-gated, default-off). "Direct-fire" =
// non-arc, non-beam bolts (PPC / autocannon / gauss). MC2_DIRECT_FIRE_STRAIGHT=1
// makes them fly STRAIGHT (no per-frame target re-track) to a one-time aim that
// is LED by the target's velocity over the bolt's flight time, so a pre-rolled
// hit on a moving target still lands. Missiles use the same aim lock by default,
// twice stock speed and a shallow launch arc. Beams keep tracking.
// MC2_PROJECTILE_SPEED_MULT scales other direct-fire travel speed (default 1.0).
// Presentation only: the impact decal library reads this event; the simulation never reads it back and draws no RNG for it.
static void emitImpact(const WeaponBoltType* t, const WeaponShotInfo& shot, const glm::vec3& from, const glm::vec3& at,
                       unsigned long targetWID)
{
	impact_presentation::onWeaponImpact(shot.masterId, t->isBeam, t->areaEffectDmg > 0.0f && t->areaEffectRad > 0.0f,
	                                    shot.damage, from, at, targetWID);
}

static bool directFireStraightEnabled (void)
{
	static const bool s = mc2::gate::get<"MC2_DIRECT_FIRE_STRAIGHT">();
	return mc2::rules::campaignToggle("@faster-weapons", s);
}
static float directFireSpeedMult (void)
{
	static const float s = mc2::gate::get<"MC2_PROJECTILE_SPEED_MULT">();   // the row reads 1 outside (0, 10]
	return mc2::rules::g_published ? (mc2::mods::selected(mc2::rules::current().mods, "@faster-weapons") ? 2.0f : 1.0f) : s;
}

// A targeted pilot shot keeps its traced point even when the engine would
// normally replace it with a randomly chosen target node.
glm::vec3 WeaponBolt::impactPoint(GameObjectPtr target) const {
	// No target, or a sight shot: the stored point; a bolt that has none ends where it is.
	if (!target || targetHotSpot == mc2::pilot::kSightPoint) return mc2::bolt_point::storedOr(targetPosition.get(), position);
	if (!mc2::bolt_point::useHitNode(target->isMech(), target->appearance != nullptr)) return target->getPositionFromHS(targetHotSpot);
	return targetHotSpot ? target->appearance->getHitNodeLeft() : target->appearance->getHitNodeRight();
}

// Use the same surface as the pilot trace, including at a shoreline where
// the cell's centre can be on the other side of the water line.
static mc2::pilot::Surface missSurface(glm::vec3 point, bool fixedPoint) {
	using mc2::pilot::Surface;
	if (fixedPoint) return mc2::pilot::surfaceAt(point);
	int row, col;
	land->worldToCell(point, row, col);
	return GameMap->getDeepWater(row, col) || GameMap->getShallowWater(row, col) ? Surface::Water : Surface::Land;
}

long WeaponBolt::update (void)
{
	ZoneScopedN("GameLogic.Projectile.Update");
	const bool missile = isMissileMaster();
	const bool fixedPoint = targetHotSpot == mc2::pilot::kSightPoint;

	glm::vec3 laserDirection;
	
	bool moveThisFrame = true;
	if (getFlag(OBJECT_FLAG_JUSTCREATED)) 
	{
		setFlag(OBJECT_FLAG_JUSTCREATED, false);
		setFlag(OBJECT_FLAG_TANGIBLE, false);
		
		hitTarget = false;
		moveThisFrame = false;
		GameObjectPtr myOwner = ObjectManager->getByWatchID(ownerWID);
		if (myOwner)
		{
			position = myOwner->getPositionFromHS(hotSpotNumber);
		}

		if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->fireSoundFX != 0)
			soundSystem->playDigitalSample((static_cast<WeaponBoltTypePtr>(getObjectType()))->fireSoundFX, position, true);
			
		if (isMissileMaster()) {
			position.x += (static_cast<int>(getWatchID(false) % 5) - 2) * 1.5f;
			position.y += (static_cast<int>((getWatchID(false) / 5) % 4) - 1) * 1.5f;
		}
		laserPosition = position;

		glm::vec3 ownerPosition = laserPosition;
		glm::vec3 actualPosition;
		mc2ToRender(actualPosition, laserPosition);

		GameObjectPtr target = ObjectManager->getByWatchID(targetWID);

		glm::vec3 targetPos;
		targetPos = glm::vec3(0.0f);
		if (target && !fixedPoint)
		{
			glm::vec3 aim = impactPoint(target);

			// Lead once at launch; missiles and straight direct fire do not re-track.
			WeaponBoltTypePtr bt = static_cast<WeaponBoltTypePtr>(getObjectType());
			if (missile || (directFireStraightEnabled() && !bt->arcEffect && !bt->isBeam))
			{
				glm::vec3 toTgt;
				toTgt = aim - ownerPosition;
				float dist = glm::length(toTgt);
				float spd  = bt->velocity * (missile ? 2.0f : directFireSpeedMult());
				float tof  = (spd > 0.01f) ? (dist / spd) : 0.0f;
				glm::vec3 lead;
				lead = target->getVelocity() * tof;
				aim = aim + lead;
			}
			setTargetPosition(aim);
		}

		if (targetPosition)
		{
			targetPos = *targetPosition;
		}
		else
		{
			//Somehow, we are updating a fresh weaponbolt which has not been connected.
			// Do not allow it to go on or we will crash for sure.
			return false;
		}
					
		laserDirection = targetPos - ownerPosition;

		if (glm::length(laserDirection) != 0.0)
			laserDirection = glm::normalize(laserDirection);

		laserDirection *= (static_cast<WeaponBoltTypePtr>(getObjectType()))->projLength;
		
		if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->isBeam)
		{
			timeLeft = (static_cast<WeaponBoltTypePtr>(getObjectType()))->beamDuration;
			actualPosition.x = -(*targetPosition).x;	//Play the beam hitting effect at the hit location
			actualPosition.y = (*targetPosition).z;
			actualPosition.z = (*targetPosition).y;
		}
		else
			timeLeft = 0.0f;

		glm::vec3 laserVelocity;
		laserVelocity = targetPos - ownerPosition;
		float distance = mc2::pilot::remainingSquared(targetHotSpot, laserVelocity.x, laserVelocity.y, laserVelocity.z);
		distanceToTarget = distance;
		halfDistanceToTarget = distance / 2.0f;
		mc2::pilot::noteBolt(ObjectManager->getByWatchID(ownerWID), ownerPosition.x, ownerPosition.y, ownerPosition.z, targetPos.x, targetPos.y, targetPos.z);
		
		goalHeight = (static_cast<WeaponBoltTypePtr>(getObjectType()))->arcHeight;
		goalHeight *= 10.0f;
		if (missile) goalHeight *= 0.25f;
	}

	GameObjectPtr myOwner = ObjectManager->getByWatchID(ownerWID);
	if (myOwner)
		position = myOwner->getPositionFromHS(hotSpotNumber);
	
	if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->isBeam)
	{
		timeLeft -= frameLength;
	}
		
	glm::vec3 ownerPosition = laserPosition;
	GameObjectPtr target = ObjectManager->getByWatchID(targetWID);
		
	glm::vec3 targetPos;
	targetPos = glm::vec3(0.0f);
	// Missiles and straight direct fire retain the lead-aim locked at spawn.
	WeaponBoltTypePtr boltType = static_cast<WeaponBoltTypePtr>(getObjectType());
	const bool directStraight =
		missile || (directFireStraightEnabled() && !boltType->arcEffect && !boltType->isBeam);
	if (target && !fixedPoint && (!hitTarget || boltType->isBeam) && !directStraight)
		setTargetPosition(impactPoint(target));

	if (targetPosition)
	{
		targetPos = *targetPosition;
	}
				
	glm::vec3 laserVelocity;
	float velMag = (static_cast<WeaponBoltTypePtr>(getObjectType()))->velocity;
	velMag *= frameLength;

	// Direct-fire travel speed preserves the pre-rolled hit/miss outcome.
	if (missile)
		velMag *= 2.0f;
	else if (!(static_cast<WeaponBoltTypePtr>(getObjectType()))->arcEffect)
		velMag *= directFireSpeedMult();

	laserVelocity = targetPos - ownerPosition;
	float distance = mc2::pilot::remainingSquared(targetHotSpot, laserVelocity.x, laserVelocity.y, laserVelocity.z);
	
	bool isArcing = false;
	if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->arcEffect)
	{
		//GoalHeight is actually the velocity
		if ( goalHeight > 0.0f )
		{
			float accel = -(static_cast<WeaponBoltTypePtr>(getObjectType()))->arcHeight * 10.0f;
			if (missile) accel *= 0.5f; // Quarter-height launch arc, half the stock duration.
			goalHeight += accel * frameLength;
			if (goalHeight >= 0.0f)
			{
				laserVelocity.z = goalHeight;
				isArcing = true;
			}
		}
	}

	if (!hitTarget)
	{
		if (!(static_cast<WeaponBoltTypePtr>(getObjectType()))->isBeam)
		{
			float lastDistanceMoved = distanceToTarget - distance;
#if MC2_SIM_TRACE
			if (target && target->isMech()) {
				const glm::vec3 tp = target->getPosition();
				MC2_SIM_TRACE_LINE("BOLT id={:d} tgt={:d} dist={:.4f} last={:.4f} tpos={:.4f},{:.4f},{:.4f} mpos={:.4f},{:.4f},{:.4f}", static_cast<int32_t>(getPartId()), static_cast<int32_t>(target->getPartId()), static_cast<double>(distance), static_cast<double>(lastDistanceMoved),
				                   static_cast<double>(targetPos.x), static_cast<double>(targetPos.y), static_cast<double>(targetPos.z), static_cast<double>(tp.x), static_cast<double>(tp.y), static_cast<double>(tp.z));
			}
#endif
			distanceToTarget = distance;
			
			if (fixedPoint ? mc2::pilot::reachedSightPoint(distance, velMag, isArcing) : lastDistanceMoved >= distance)
			{
				if (target && target->isMover() && isMissileMaster() &&
					static_cast<MoverPtr>(target)->interceptMissile()) {
					traceCombat("intercept", "ams", target, &weaponShot);
					hitTarget = true;
					weaponShot.damage = 0.0f;
					targetWID = 0;
					armRetireDeadline();
					return false;
				}
				hitTarget = TRUE;
				if (target) traceCombat("impact", "hit");
				hitLeft = (static_cast<WeaponBoltTypePtr>(getObjectType()))->afterHitTime;

				// Arrival is authoritative; visual impact starts from the completed snapshot.
				const auto surface = target ? mc2::pilot::Surface::Air : missSurface(*targetPosition, fixedPoint);

				if (target)
				{
					const glm::vec3 hotSpot = impactPoint(target);
					emitImpact(boltType, weaponShot, ownerPosition, hotSpot, targetWID);   // projectile arrival
					laserPosition = hotSpot;
				}
				else
				{
					glm::vec3 hotSpot = *targetPosition;
					if (surface == mc2::pilot::Surface::Water)
					{
						traceCombat("impact", "water_miss");

					}
					else
					{
						traceCombat("impact", "miss");
						if (surface == mc2::pilot::Surface::Land) emitImpact(boltType, weaponShot, ownerPosition, hotSpot, 0);
					}

					laserPosition = hotSpot;
				}
				
				if (target)
				{
					GameObjectPtr owner = ObjectManager->getByWatchID(ownerWID);
					if (owner)
					{
						if (target->getPosition().z < owner->getPosition().z)
						{
							glm::vec3 targetPos = target->getPosition();
							glm::vec3 ownerPos = owner->getPosition();
							
							float zDistance = ownerPos.z - targetPos.z;
							targetPos.z = ownerPos.z = 0.0f;
							
							glm::vec3 distance;
							distance = ownerPos - targetPos;
							
							float yDistance = glm::length(distance);
							
							float angle = mc2_atan2(zDistance,yDistance) * RADS_TO_DEGREES;
							
							if (RollDice(angle * BaseHeadShotElevation))
							{
								weaponShot.hitLocation = 0;		//Make it a head shot!
							}
							
						}
					}
					
					if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum &&
						((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg > 0.0f) &&
						((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad > 0.0f))
					{

						// The explosion owns area damage for both hits and misses.
						auto* blast = ObjectManager->createExplosion((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum,
														nullptr,*targetPosition,
														isMissileMaster()
														? weaponShot.damage : (static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg,
														(static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad);
						if (blast) blast->hitAttackerWID = weaponShot.attackerWID;	// ACCESS-12 DamageTaken: neighbours are this weapon's hit
						deliverAimedAreaHit(blast);	// a called shot keeps its chosen part when the missile keeps its target too
					}
					else
					{
						submitDamage(target);
					}
					applySoftSplash(laserPosition, targetWID);
				}
				else if (targetPosition && (aimedTargetWID || surface != mc2::pilot::Surface::Air))
				{

					if (!fixedPoint || surface != mc2::pilot::Surface::Air) {
						int cellRow{}, cellCol{};
		
						land->worldToCell(*targetPosition, cellRow, cellCol);
						if (GameMap->getMine(cellRow, cellCol) == 1)
						{
							ObjectManager->createExplosion(MINE_EXPLOSION_ID, nullptr, *targetPosition, MineSplashDamage, MineSplashRange * worldUnitsPerMeter);
							GameMap->setMine(cellRow, cellCol, 2);
						}
					}

					if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum &&
						((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg > 0.0f) &&
						((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad > 0.0f))
					{

						// Exclude the located target, rather than suppressing the entire blast.
						float areaDmg = isMissileMaster()
							? weaponShot.damage : (static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg;

						// The explosion owns area damage for both hits and misses.
						auto* explosion = ObjectManager->createExplosion((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum,
														nullptr,*targetPosition,
														areaDmg,
														(static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad);
						if (explosion) explosion->hitAttackerWID = weaponShot.attackerWID;	// ACCESS-12 DamageTaken: neighbours are this weapon's hit
						deliverAimedAreaHit(explosion);
					}
					applySoftSplash(*targetPosition, 0);
				}
				armRetireDeadline();
			}
		}
		else
		{
			if (timeLeft < 0.0)
			{
				hitTarget = TRUE;
				if (target) traceCombat("impact", "hit");

				const auto surface = target ? mc2::pilot::Surface::Air : missSurface(*targetPosition, fixedPoint);

				if (target)
				{
					const glm::vec3 hotSpot = impactPoint(target);
					emitImpact(boltType, weaponShot, position, hotSpot, targetWID);   // beam end on the target
				}
				else
				{
					glm::vec3 hotSpot = *targetPosition;
					if (surface == mc2::pilot::Surface::Water)
					{
						traceCombat("impact", "water_miss");

					}
					else
					{
						traceCombat("impact", "miss");
						if (surface == mc2::pilot::Surface::Land) emitImpact(boltType, weaponShot, position, hotSpot, 0);
					}

				}
				
				if (target)
				{
					GameObjectPtr owner = ObjectManager->getByWatchID(ownerWID);
					if (owner)
					{
						if (target->getPosition().z < owner->getPosition().z)
						{
							glm::vec3 targetPos = target->getPosition();
							glm::vec3 ownerPos = owner->getPosition();

							float zDistance = ownerPos.z - targetPos.z;
							targetPos.z = ownerPos.z = 0.0f;

							glm::vec3 distance;
							distance = ownerPos - targetPos;

							float yDistance = glm::length(distance);

							float angle = mc2_atan2(zDistance,yDistance) * RADS_TO_DEGREES;

							if (RollDice(angle * BaseHeadShotElevation))
							{
								weaponShot.hitLocation = 0;		//Make it a head shot!
							}
						}
					}
					
					if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum &&
						((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg > 0.0f) &&
						((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad > 0.0f))
					{

						// The explosion owns area damage for both hits and misses.
						auto* blast = ObjectManager->createExplosion((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum,
														nullptr,*targetPosition,
														isMissileMaster()
														? weaponShot.damage : (static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg,
														(static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad);
						if (fixedPoint) deliverAimedAreaHit(blast);
						if (blast) blast->hitAttackerWID = weaponShot.attackerWID;	// ACCESS-12 DamageTaken: neighbours are this weapon's hit
					}
					else
					{
						submitDamage(target);
					}
				}
				else if (targetPosition && (aimedTargetWID || surface != mc2::pilot::Surface::Air))
				{

					if (!fixedPoint || surface != mc2::pilot::Surface::Air) {
						int cellRow{}, cellCol{};
		
						land->worldToCell(*targetPosition, cellRow, cellCol);
						if (GameMap->getMine(cellRow, cellCol) == 1)
						{
							ObjectManager->createExplosion(MINE_EXPLOSION_ID, nullptr, *targetPosition, MineSplashDamage, MineSplashRange * worldUnitsPerMeter);
							GameMap->setMine(cellRow, cellCol, 2);
						}
					}
					
					if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum &&
						((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg > 0.0f) &&
						((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad > 0.0f))
					{

						// The explosion owns area damage for both hits and misses.
						auto* blast = ObjectManager->createExplosion((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum,
														nullptr,*targetPosition,
														isMissileMaster()
														? weaponShot.damage : (static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg,
														(static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad);
						if (fixedPoint) deliverAimedAreaHit(blast);
						if (blast) blast->hitAttackerWID = weaponShot.attackerWID;	// ACCESS-12 DamageTaken: neighbours are this weapon's hit
					}
				}
				armRetireDeadline();
			}
		}
	}
	
	//Actually move the effect toward the target
	// But only AFTER the first Start for the effect
	// Otherwise, weapon moves one time of flight distant
	if (!hitTarget)
	{
		laserVelocity = flightStep(laserVelocity, velMag, frameLength, isArcing, !moveThisFrame);
		laserPosition += laserVelocity;
	
		laserDirection = -laserVelocity;
		if (glm::length(laserDirection) != 0.0)
			laserDirection = glm::normalize(laserDirection);
	}

	if (hitTarget) hitLeft -= frameLength;
	// Gameplay retirement never reads particle completion or visibility.
	return !(hitTarget && retireDeadline.armed &&
	         mission->getCombatClock().ticks >= retireDeadline.tick);
}

glm::vec3 WeaponBolt::flightStep(glm::vec3 velocity, float distance, float dt, bool arcing, bool firstFrame)
{
	return mc2::fx_packet::flightStep(velocity, distance, dt, arcing, firstFrame);
}

glm::vec3 WeaponBolt::beamWiggleOffset(float width)
{
	return {mc2_appearance_rng::randomNumber(width * 2) - width,
		mc2_appearance_rng::randomNumber(width * 2) - width,
		mc2_appearance_rng::randomNumber(width * 2) - width};
}

void WeaponBolt::buildBeamVertices(glm::vec3* edge, glm::vec3* side, const glm::vec3& start,
	const glm::vec3& end, const glm::vec3& direction, float width)
{
	mc2::fx_packet::buildBeamVertices(edge, side, start, end, direction, width);
}

void WeaponBolt::buildProjectileVertices(glm::vec3* edge, const glm::vec3& head,
	const glm::vec3& direction, float width, float bulgeLength, float length)
{
	mc2::fx_packet::buildProjectileVertices(edge, head, direction, width, bulgeLength, length);
}

void WeaponBolt::updatePresentation()
{
	if (!targetPosition || getFlag(OBJECT_FLAG_JUSTCREATED)) return;
	const bool missile = isMissileMaster();
	const bool allowLight = mc2::missileFlightLightAllowed(missile, hitTarget);
	auto* myOwner = ObjectManager->getByWatchID(ownerWID);
	auto* target = ObjectManager->getByWatchID(targetWID);
	visualPosition = laserPosition;
	glm::vec3 visualTarget = *targetPosition;
	// The drawn hardpoint is the owner's live presentation pose; the simulated launch point (a missing node falls back to the
	// unit position there) only paces flight and damage. The trail leaves the drawn hardpoint and settles onto the course.
	const glm::vec3 hardpoint = myOwner ? myOwner->getPositionFromHS(hotSpotNumber) : position;
	visualOrigin = hardpoint;
	hasVisualOrigin = myOwner != nullptr;
	if (!presentationStarted) launchDrawOffset = hardpoint - position;
	if (!launchDrawn) launchPoint = hardpoint;   // a rocket waiting for its turn stays on the drawn rack
	if (missile) {
		visualTarget = impactPoint(target);
		visualPosition = hitTarget ? visualTarget
			: missilePresentationPosition(laserPosition, position, *targetPosition, visualTarget);
		visualPosition.z = std::max(visualPosition.z, TerrainRuntime::groundElevation(visualPosition) + 1.0f);
	}
	// The saved laserVertices/laserSide keep the simulated origin (save bytes do not move); drawVertices/drawSide carry the drawn one.
	const glm::vec3 savedVisual = visualPosition;
	if (!hitTarget && !static_cast<WeaponBoltTypePtr>(getObjectType())->isBeam)
		visualPosition += launchOffsetRemaining(launchDrawOffset, laserPosition, position, *targetPosition);
	if (missile && !launchDrawn) {
		// The draw's own test on the draw's own inputs (drawPacket): the first frame it shows the rocket fixes the launch point.
		const auto slot = mc2::fx_packet::stampedRocket(salvoPlace, salvoSize, mc2::missile_model::kMaxRockets);
		mc2::missile_model::SalvoInput in;
		in.launch = launchPoint; in.aim = *targetPosition; in.current = visualPosition;
		in.count = slot.count; in.firstRocket = slot.firstRocket;
		in.flight = mc2::fx_packet::missileFlightSeconds(launchPoint, *targetPosition, static_cast<WeaponBoltTypePtr>(getObjectType())->velocity);
		mc2::missile_model::Rocket rocket;
		launchDrawn = mc2::missile_model::salvoRockets(in, &rocket, 1) > 0;
	}
	glm::vec3 laserDirection = visualTarget - (hitTarget ? hardpoint : visualPosition);
	if (glm::length(laserDirection) > 0.0f) laserDirection = glm::normalize(laserDirection);
	glm::vec3 savedDirection = visualTarget - (hitTarget ? position : savedVisual);
	if (glm::length(savedDirection) > 0.0f) savedDirection = glm::normalize(savedDirection);
	bool inView = true;
	const auto start = [&](gosFX::EffectPtr& effect, const glm::vec3& at) {
		if (!effect) return;
		glm::vec3 world; mc2ToRender(world, at);
		glm::mat4 origin(1.0f); mc2::math::buildTranslation(origin, world);
		gosFX::Effect::ExecuteInfo info(static_cast<Stuff::Time>(scenarioTime), &origin, nullptr);
		effect->Start(&info);
	};
	if (!presentationStarted) {
		presentationStarted = true;
		muzzleStartTime = scenarioTime;
		createPresentationResources();
		start(gosEffect, visualPosition);
		start(muzzleEffect, hardpoint);
	}
	if (hitTarget && !presentationImpactStarted) {
		presentationImpactStarted = true;
		mc2::tick::releaseEffect(gosEffect);
		const bool water = !target && missSurface(*targetPosition, targetHotSpot == mc2::pilot::kSightPoint) == mc2::pilot::Surface::Water;
		if (target) {
			mc2::tick::releaseEffect(missEffect); mc2::tick::releaseEffect(waterMissEffect); start(hitEffect, visualPosition);
		} else if (water) {
			mc2::tick::releaseEffect(hitEffect); mc2::tick::releaseEffect(missEffect);
			auto at = *targetPosition; at.z = Terrain::waterElevation; start(waterMissEffect, at);
		} else {
			mc2::tick::releaseEffect(hitEffect); mc2::tick::releaseEffect(waterMissEffect); start(missEffect, *targetPosition);
		}
	}
	if (static_cast<WeaponBoltTypePtr>(getObjectType())->isBeam) {
		startUV += static_cast<WeaponBoltTypePtr>(getObjectType())->uvAnimRate * frameLength;
		gosTextureHandle = mc2::textures::sourceId(mcTextureHandle);
	}
   	if (gosEffect && gosEffect->IsExecuted())
   	{
		glm::vec3 actualPosition;
		if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->isBeam)
		{
			actualPosition.x = -(*targetPosition).x;	//Play the beam hitting effect at the hit location
			actualPosition.y = (*targetPosition).z;
			actualPosition.z = (*targetPosition).y;
		}
		else
		{
			mc2ToRender(actualPosition, visualPosition);
		}
	
		glm::mat4 	shapeOrigin;
		glm::mat4 	localToWorld;
		glm::mat4 	localResult;
			
		mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
		mc2::math::buildTranslation(shapeOrigin, actualPosition);
		
		const float rotation = -world_angle_between(visualPosition, visualTarget);
		
		glm::quat effectRot;
		effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f,rotation * DEGREES_TO_RADS,0.0f));
		localToWorld = mc2::math::multiply(gosFX::Effect_Against_Motion, effectRot);
		localResult = localToWorld * shapeOrigin;
 
		mc2::math::Obb boundingBox;
   		gosFX::Effect::ExecuteInfo info(static_cast<Stuff::Time>(scenarioTime),&localResult,&boundingBox);

		bool result = gosEffect->Execute(&info);
		if (!result)
		{
			mc2::tick::releaseEffect(gosEffect);		//Effect is over.  Otherwise, wait until hit!
		}
   	}
	
	if (muzzleEffect && muzzleFlashOver(weaponEffects->GetEffectMuzzleFlashName(effectId), scenarioTime - muzzleStartTime))
		mc2::tick::releaseEffect(muzzleEffect);
   	if (muzzleEffect && muzzleEffect->IsExecuted())
   	{
		// The bolt's own position freezes when gameplay retires it; the flash keeps following the gun.
		const auto muzzle = muzzlePresentationFrame(myOwner ? &hardpoint : nullptr, position, visualTarget,
			myOwner ? myOwner->getRotation() : 0.0f);
		static const bool s_mgFxTrace = mc2_diag::tagRequested("MG_FX");
		static int s_mgFxLines = 0;
		extern uint32_t g_mc2RenderFrame;
		if (s_mgFxTrace && myOwner && s_mgFxLines < 600) {
			++s_mgFxLines;
			const glm::vec3 v = myOwner->getVelocity();
			mc2::fmt::print_out("[MG_FX v1] frame={:d} bolt={:d} effect={} alive={:d} owner_speed={:.2f} owner_rot={:.1f} fire_yaw={:.1f} drift_used={:.3f} drift_stale={:.3f}\n",
				mc2::fmt::as_u32(g_mc2RenderFrame), mc2::fmt::as_i32(getWatchID(false)),
				weaponEffects->GetEffectMuzzleFlashName(effectId), getExists() ? 1 : 0,
				glm::length(glm::vec2(v)), myOwner->getRotation(), muzzle.yawDeg,
				glm::length(muzzle.at - hardpoint), glm::length(position - hardpoint));
		}
		glm::vec3 mPosition;
		mc2ToRender(mPosition, muzzle.at);

		glm::mat4 	shapeOrigin;
		glm::mat4 	localToWorld;
		glm::mat4 	localResult;

		mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
		mc2::math::buildTranslation(shapeOrigin, mPosition);

		glm::quat effectRot;
		effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f, muzzle.yawDeg * DEGREES_TO_RADS, 0.0f));

		localToWorld = mc2::math::multiply(gosFX::Effect_Into_Motion, effectRot);
		localResult = localToWorld * shapeOrigin;
			
 		mc2::math::Obb boundingBox;
   		gosFX::Effect::ExecuteInfo info(static_cast<Stuff::Time>(scenarioTime),&localResult,&boundingBox);

		bool result = muzzleEffect->Execute(&info);
		if (!result)
		{
			mc2::tick::releaseEffect(muzzleEffect);		//Effect is over.  Otherwise, wait until hit!
		}

   	}

	if (!hitTarget && !(static_cast<WeaponBoltTypePtr>(getObjectType()))->isBeam)
	{
		//--------------------------------------------------------------------------------------
		// LaserPosition is front of projectile, laserVertices[0] is top vertex of bulge.
		// LaserVertices[1] is bottom vertex of bulge, laservertices[2] is back of projectile,
		// and laservertices[3] is the middle of the bulge.	
		const auto* type = static_cast<WeaponBoltTypePtr>(getObjectType());
		buildProjectileVertices(laserVertices, savedVisual, savedDirection, type->bulgeWidth,
			type->bulgeLength, type->projLength);
		buildProjectileVertices(drawVertices, visualPosition, laserDirection, type->bulgeWidth,
			type->bulgeLength, type->projLength);
	
		if (allowLight && (static_cast<WeaponBoltTypePtr>(getObjectType()))->lightSource && !pointLight && (lightId != -1))
		{
			pointLight = (static_cast<WeaponBoltTypePtr>(getObjectType()))->getLight();
			lightId = eye->addWorldLight(pointLight);
			if (lightId == -1)
			{
				//NO LIGHT ALLOWED!  TOO Many in World!
				// LightId is now -1 which will cause this to NEVER make a light!
				std::free(pointLight);
				pointLight = nullptr;
			}
		}
	}
	else if (!hitTarget && (static_cast<WeaponBoltTypePtr>(getObjectType()))->isBeam)
	{
		hsPos = impactPoint(target);

		float beamWiggle = (static_cast<WeaponBoltTypePtr>(getObjectType()))->beamWiggle;
		if (targetHotSpot != mc2::pilot::kSightPoint) hsPos += beamWiggleOffset(beamWiggle);

		buildBeamVertices(laserVertices, laserSide, position, hsPos, savedDirection,
			(static_cast<WeaponBoltTypePtr>(getObjectType()))->bulgeWidth);
		buildBeamVertices(drawVertices, drawSide, hardpoint, hsPos, laserDirection,
			(static_cast<WeaponBoltTypePtr>(getObjectType()))->bulgeWidth);
 	}

	if (pointLight)
	{
		if (missile) {
			pointLight->SetaRGB(0x00ff6018);
			pointLight->SetIntensity(allowLight ? std::min(0.12f, static_cast<WeaponBoltTypePtr>(getObjectType())->intensity) : 0.0f);
			pointLight->SetFalloffDistances(4.0f, 65.0f);
		}
		glm::vec3 ourPosition;
		mc2ToRender(ourPosition, visualPosition);

		pointLight->direction = ourPosition;

		glm::mat4 lightToWorldMatrix;
		mc2::math::buildTranslation(lightToWorldMatrix, ourPosition);
		mc2::math::buildRotation(lightToWorldMatrix, mc2::math::Euler(0.0f,0.0f,0.0f));
		pointLight->SetLightToWorld(&lightToWorldMatrix);
		pointLight->SetPosition(&visualPosition);
	}
		
 	if (hitTarget)
	{

		if (gosEffect && (hitLeft < 0.0f))
		{
			mc2::tick::releaseEffect(gosEffect);
			
			if (pointLight)
			{
				eye->removeWorldLight(lightId,pointLight);
				std::free(pointLight);
				pointLight = nullptr;
			}
 		}
		
		if (hitEffect && hitEffect->IsExecuted())
		{
			glm::vec3 hotSpot = impactPoint(target);
				
			glm::vec3 tPosition;
			mc2ToRender(tPosition, hotSpot);
		
			glm::mat4 	shapeOrigin;
			glm::mat4 	localToWorld;
				
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, tPosition);
	
			mc2::math::Obb boundingBox;
			gosFX::Effect::ExecuteInfo info(static_cast<Stuff::Time>(scenarioTime),&shapeOrigin,&boundingBox);
	
			bool result = hitEffect->Execute(&info);
			if (!result)
			{
				if (hitEffect)
				{
					mc2::tick::releaseEffect(hitEffect);		//Effect is over.  Otherwise, wait until hit!
				}
					
				inView = FALSE;
				
				if (pointLight)
				{
					eye->removeWorldLight(lightId,pointLight);
					std::free(pointLight);
					pointLight = nullptr;
				}
				
				if (muzzleEffect)
				{
					mc2::tick::releaseEffect(muzzleEffect);
				}
			}
		}
		else
		{
			if (hitEffect)
			{
				mc2::tick::releaseEffect(hitEffect);		//Effect is over.  Otherwise, wait until hit!
			}
				
			if (pointLight)
			{
				eye->removeWorldLight(lightId,pointLight);
				std::free(pointLight);
				pointLight = nullptr;
			}
		}
		
		if (missEffect && missEffect->IsExecuted())
		{
			glm::vec3 hotSpot = impactPoint(target);
				
			glm::vec3 tPosition;
			mc2ToRender(tPosition, hotSpot);
		
			glm::mat4 	shapeOrigin;
			glm::mat4 	localToWorld;
				
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, tPosition);
	
			mc2::math::Obb boundingBox;
			gosFX::Effect::ExecuteInfo info(static_cast<Stuff::Time>(scenarioTime),&shapeOrigin,&boundingBox);
	
			bool result = missEffect->Execute(&info);
			if (!result)
			{
				if (missEffect)
				{
					mc2::tick::releaseEffect(missEffect);		//Effect is over.  Otherwise, wait until hit!
				}
					
				if (muzzleEffect)
				{
					mc2::tick::releaseEffect(muzzleEffect);
				}
				
				inView = FALSE;
				
				if (pointLight)
				{
					eye->removeWorldLight(lightId,pointLight);
					std::free(pointLight);
					pointLight = nullptr;
				}
			}
		}
		else
		{
			if (missEffect)
			{
				mc2::tick::releaseEffect(missEffect);		//Effect is over.  Otherwise, wait until hit!
			}
				
			if (pointLight)
			{
				eye->removeWorldLight(lightId,pointLight);
				std::free(pointLight);
				pointLight = nullptr;
			}
		}
		
		if (waterMissEffect && waterMissEffect->IsExecuted())
		{
			glm::vec3 hotSpot = impactPoint(target);
				
			glm::vec3 tPosition;
			tPosition.x = -hotSpot.x;
			tPosition.y = Terrain::waterElevation; 
			tPosition.z = hotSpot.y;
		
			glm::mat4 	shapeOrigin;
			glm::mat4 	localToWorld;
				
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, tPosition);
	
			mc2::math::Obb boundingBox;
			gosFX::Effect::ExecuteInfo info(static_cast<Stuff::Time>(scenarioTime),&shapeOrigin,&boundingBox);
	
			bool result = waterMissEffect->Execute(&info);
			if (!result)
			{
				if (waterMissEffect)
				{
					mc2::tick::releaseEffect(waterMissEffect);		//Effect is over.  Otherwise, wait until hit!
				}
					
				if (muzzleEffect)
				{
					mc2::tick::releaseEffect(muzzleEffect);
				}
				
				inView = FALSE;
				
				if (pointLight)
				{
					eye->removeWorldLight(lightId,pointLight);
					std::free(pointLight);
					pointLight = nullptr;
				}
			}
		}
		else
		{
			if (waterMissEffect)
			{
				mc2::tick::releaseEffect(waterMissEffect);		//Effect is over.  Otherwise, wait until hit!
			}
				
			if (pointLight)
			{
				eye->removeWorldLight(lightId,pointLight);
				std::free(pointLight);
				pointLight = nullptr;
			}
		}

		if (!waterMissEffect && !hitEffect && !missEffect && !gosEffect)
			inView = false;
	}
	
	// Trail history survives the batcher's per-frame flush. CPU effects and impact tails
	// own their presentation, so GPU trails are limited to otherwise unrepresented flight.
	if (gpu_trail_kind != mc2::particles::GpuTrailKind::None && !gosEffect && !hitTarget) {
		// Trail positions belong to the projectile in render space, not the launcher hotspot.
		glm::vec3 swapped;
		mc2ToRender(swapped, visualPosition);
		trail_history[trail_head] = swapped;
		trail_head = static_cast<uint8_t>((trail_head + 1) % kTrailHistoryMax);
		if (trail_count < kTrailHistoryMax) ++trail_count;

		if (trail_count >= 2) {
			int oldest = (static_cast<int>(trail_head) - static_cast<int>(trail_count)
			              + kTrailHistoryMax) % kTrailHistoryMax;
			int prev_i = oldest;
			for (int i = 1; i < trail_count; ++i) {
				int cur_i = (oldest + i) % kTrailHistoryMax;
				mc2::particles::GpuTrailEmitter::Spawn(
					gpu_trail_kind,
					trail_history[prev_i],
					trail_history[cur_i],
					/*deltaT*/ frameLength);
				prev_i = cur_i;
			}
		}
	}

	if (!inView && !getExists()) destroy();
}
