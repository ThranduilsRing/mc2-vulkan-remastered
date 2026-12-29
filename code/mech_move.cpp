// BattleMech: jump and ground movement: updateJump, pivotTo, move goals/paths, updateMovement, torso, jump FX positions.
// Declared in the class headers; shared names in mech_internal.h.
#include "mech_internal.h"
#include "mc2fmt.h"
#include "mc2_diag_verbose.h"
#include "pilot_drive.h"
#include "pilot_drive_core.h"
#include "mover_sim_rules.h"
#include "jump_target.h"



bool BattleMech::updateJump (void) {

	// We can turn after lifting off in a jump.
	if (!isJumping())
		return(false);

	if (appearance->isJumpSetup()) 
	{
		if (MPlayer && !MPlayer->isServer()) 
		{
			// Handled elsewhere, for client...
			if (distanceFrom(jumpGoal) > 8.0) 
			{
				appearance->setJumpParameters(jumpGoal);
				appearance->setGestureGoal(6);
				control.settings.mech.throttle = 100;
			}
		}
		else 
		{
			appearance->setGestureGoal(6);
			control.settings.mech.throttle = 100;
			return(true);
		}
	}
	else if (appearance->isJumpAirborne()) 
	{
		if (!playedJumpSFX)
		{
			playedJumpSFX = true;
			soundSystem->playDigitalSample(JUMPJETS,getPosition(),true);
		}
		
		/*
		float turnRate = 0.0;
		float relFacing = relFacingTo(jumpGoal);
		if ((relFacing < -2.0) || (relFacing > 2.0)) 
		{
			// We can and will shift facing to destination...
			turnRate = -relFacing * frameLength;
			float maxRate = tonnageTurnRate[tonnage >= 110.0f ? 109 : (tonnage >= 0.0f ? static_cast<long>(tonnage) : 0)] * frameLength;
			if (turnRate < 0.0f)
				maxRate = -maxRate;

			if (turnRate > 0.0f)
			{
				if (maxRate > turnRate)
					maxRate = turnRate;
			}
			else if (turnRate < 0.0f)
			{
				if (maxRate < turnRate)
					maxRate = turnRate;
			}
						
		}
		*/
		
		// Do not rotate mech anymore in the jumps!
		// Mech's velocity take it right to point.
		control.settings.mech.rotate = 0.0f;
		return(true);
	}
	else if (!appearance->isInJump()) 
	{
		inJump = false;
		playedJumpSFX = false;
		lastJumpTime = scenarioTime;
		MovePathPtr path = pilot->getMovePath();
		pilot->resumePath();
		// Only the order that launched this jump completes with it; a replacement order given in flight is left alone.
		TacticalOrderPtr launching = pilot->getCurTacOrder();
		const bool launchingOrderStands = (MPlayer && !MPlayer->isServer()) || (launching->isJumpOrder() &&
			launching->moveParams.wayPath.points[0] == jumpGoal.x && launching->moveParams.wayPath.points[1] == jumpGoal.y);
		if (launchingOrderStands)
			path->curStep++;

		// Let's record our last valid position, in case we need to
		// crawl back from impassable terrain we get knocked onto.
		// Ultimately, this SHOULD NOT be necessary once we agree
		// on a new gesture/movement system... gd 6/2/97
		lastValidPosition = position;

		pilotingCheck(PILOTCHECK_SITUATION_JUMPING);
		
		if (launchingOrderStands)
			pilot->getCurTacOrder()->setStage(3);	//We're done.
		if (queueStartAfterLanding) {
			queueStartAfterLanding = false;
			if (!pilot->getExecutingTacOrderQueue() && pilot->getNumTacOrdersQueued()) {
				pilot->setExecutingQueue(true);
				pilot->executeTacOrderQueue();
			}
		}
		return(true);
	}

	return(true);
}

bool BattleMech::pivotTo (void) {

	MovePathPtr path = pilot->getMovePath();
	long moveState = pilot->getMoveState();
	long moveStateGoal = pilot->getMoveStateGoal();
	bool isRunning = false;
	if (MPlayer && !MPlayer->isServer())
		isRunning = moveChunk.run;
	else
		isRunning = (pilot->getMovePath()->numStepsWhenNotPaused > 0) && pilot->getMoveRun();

	bool hasTarget = false;
	glm::vec3 targetPosition;
	GameObjectPtr target = pilot->getCurrentTarget();
	float relFacingToTarget = 0.0;
	if (target) 
	{
		targetPosition = target->getPosition();
		relFacingToTarget = relFacingTo(targetPosition);
		hasTarget = true;
	}
	else if (pilot->getCurTacOrder()->code == TACTICAL_ORDER_ATTACK_POINT) 
	{
		targetPosition = pilot->getAttackTargetPoint();
		relFacingToTarget = relFacingTo(targetPosition);
		hasTarget = true;
	}

	if (moveState == MOVESTATE_PIVOT_FORWARD) 
	{
		if ((moveStateGoal == MOVESTATE_PIVOT_FORWARD) || (moveStateGoal == MOVESTATE_FORWARD)) 
		{
			if ((path->numStepsWhenNotPaused > 0) && (path->curStep < path->numStepsWhenNotPaused)) 
			{
				glm::vec3 wayPt = path->stepList[path->curStep].destination;

				appearance->setGestureGoal(MECH_STATE_STANDING);
				control.settings.mech.throttle = 100;
				float relFacingToWayPt = relFacingTo(wayPt);
				if ((relFacingToWayPt < -5.0) || (relFacingToWayPt > 5.0)) {
					float turnRate = -relFacingToWayPt;
					float maxRate = tonnageTurnRate[tonnage >= 110.0f ? 109 : (tonnage >= 0.0f ? static_cast<long>(tonnage) : 0)] * frameLength;
					turnRate = mc2::mover_sim::clampPivotTurn(turnRate, maxRate);
					if (mc2_diag::tagRequested("PATH"))
						mc2::fmt::print_err("[PIVOT v1] part={} t={:.3f} rel={:.2f} turn={:.3f} max={:.3f}\n", getPartId(), scenarioTime,
							relFacingToWayPt, turnRate, maxRate);
					control.settings.mech.rotate = turnRate;
					control.settings.mech.pivot = true;

					NewRotation = turnRate;
					return(true);
				}
				else
				{
					if (mc2_diag::tagRequested("PATH"))
						mc2::fmt::print_err("[PIVOT v1] part={} t={:.3f} rel={:.2f} done\n", getPartId(), scenarioTime, relFacingToWayPt);
					pilot->setMoveState(MOVESTATE_FORWARD);
					if (pilot->getMoveTwisting())
						pilot->setMoveTwisting(false);
				}
			}
			else
				pilot->setMoveStateGoal(MOVESTATE_FORWARD /*MOVESTATE_STAND*/);
		}
		else
			pilot->setMoveState(MOVESTATE_FORWARD /*MOVESTATE_STAND*/);
	}
	else if (moveState == MOVESTATE_PIVOT_REVERSE) 
	{
		if ((moveStateGoal == MOVESTATE_PIVOT_REVERSE) || (moveStateGoal == MOVESTATE_REVERSE)) 
		{
			if ((path->numStepsWhenNotPaused > 0) && (path->curStep < path->numStepsWhenNotPaused)) 
			{
				glm::vec3 wayPt = path->stepList[path->curStep].destination;

				appearance->setGestureGoal(MECH_STATE_STANDING);
				control.settings.mech.throttle = 100;
				float relFacingToWayPt = relFacingTo(wayPt);
				if ((relFacingToWayPt > -175.0) && (relFacingToWayPt < 175.0)) {
					float turnRate = 0.0;
					if (hasTarget && !isRunning) {
						if (pivotDirection == -1) {
							if (relFacingToTarget < 0)
								pivotDirection = 0;
							else
								pivotDirection = 1;
						}
						if (pivotDirection == 0)
							turnRate = 180.0 - relFacingToWayPt;
						else
							turnRate = -180.0 - relFacingToWayPt;
					}
					else {
						if (relFacingToWayPt < 0)
							turnRate = -180.0 - relFacingToWayPt;
						else
							turnRate = 180.0 - relFacingToWayPt;
					}
					
					float maxRate = tonnageTurnRate[tonnage >= 110.0f ? 109 : (tonnage >= 0.0f ? static_cast<long>(tonnage) : 0)] * frameLength;
					if (fabs(turnRate) > maxRate) {
						if (turnRate > 0)
							turnRate = maxRate;
						else
							turnRate = -maxRate;
					}
 					control.settings.mech.rotate = turnRate;
					control.settings.mech.pivot = true;

					NewRotation = turnRate;
					return(true);
				}
				else {
					if (pilot->getMoveTwisting())
						pilot->setMoveTwisting(false);
						
					if (moveStateGoal == MOVESTATE_REVERSE) 
						pilot->setMoveState(MOVESTATE_REVERSE);
					else
						pilot->setMoveStateGoal(MOVESTATE_FORWARD /*MOVESTATE_STAND*/);
				}
			}
			else
				pilot->setMoveStateGoal(MOVESTATE_FORWARD /*MOVESTATE_STAND*/);
		}
		else
			pilot->setMoveState(MOVESTATE_FORWARD /*MOVESTATE_STAND*/);
	}
	else if (moveState == MOVESTATE_PIVOT_TARGET) {
		if (moveStateGoal == MOVESTATE_PIVOT_TARGET) {
			if (isRunning || !hasTarget) {
				pilot->setMoveStateGoal(MOVESTATE_FORWARD /*MOVESTATE_STAND*/);
				if (!pilot->isYielding() && !pilot->isWaitingForPoint())
					pilot->resumePath();
				pivotDirection = -1;
				return(false);
			}
			
			appearance->setGestureGoal(MECH_STATE_STANDING);
			control.settings.mech.throttle = 100;
			float fireArc = isTurnOrder(*pilot->getCurTacOrder()) ? TURN_ORDER_ARC - 1.0f : getFireArc();
			if ((relFacingToTarget < -fireArc) || (relFacingToTarget > fireArc)) {
				float turnRate = -relFacingToTarget;
				float maxRate = tonnageTurnRate[tonnage >= 110.0f ? 109 : (tonnage >= 0.0f ? static_cast<long>(tonnage) : 0)] * frameLength;
				if (fabs(turnRate) > maxRate) {
					if (turnRate > 0)
						turnRate = maxRate;
					else
						turnRate = -maxRate;
				}
				control.settings.mech.rotate = turnRate;
				control.settings.mech.pivot = true;

				NewRotation = turnRate;
				return(true);
			}
			else 
				pilot->setMoveStateGoal(MOVESTATE_FORWARD /*MOVESTATE_STAND*/);
		}
		else
			pilot->setMoveState(MOVESTATE_FORWARD /*MOVESTATE_STAND*/);
	}
	else {
		if ((moveStateGoal == MOVESTATE_PIVOT_TARGET) || (moveStateGoal == MOVESTATE_PIVOT_FORWARD) || (moveStateGoal == MOVESTATE_PIVOT_REVERSE))
			pilot->setMoveState(moveStateGoal);
	}

	if (!pilot->isYielding() && !pilot->isWaitingForPoint())
		pilot->resumePath();
		
	pivotDirection = -1;
	return(false);
}

SpeedState BattleMech::getSpeedState (void) {

	return(static_cast<SpeedState>(mechSpeedStateArray[appearance->getCurrentGestureId()]));
}

void BattleMech::updateMoveStateGoal (void) {

	MovePathPtr path = pilot->getMovePath();

	glm::vec3 targetPosition;
	targetPosition = glm::vec3(0.0f);
	GameObjectPtr target = pilot->getLastTarget();
	bool hasTarget = false;
	if (target) {
		targetPosition = target->getPosition();
		hasTarget = true;
		}
	else if (pilot->getCurTacOrder()->code == TACTICAL_ORDER_ATTACK_POINT) {
		targetPosition = pilot->getAttackTargetPoint();
		hasTarget = true;
	}

	long moveStateGoal = pilot->getMoveStateGoal();
	if (path->numSteps > 0) {
		if (MPlayer && !MPlayer->isServer()) {
			if (moveChunk.run || (legStatus == LEG_STATUS_IMPAIRED_LEFT) || (legStatus == LEG_STATUS_IMPAIRED_RIGHT)) {
				pilot->setMoveStateGoal(MOVESTATE_FORWARD);
				return;
			}
			}
		else {
			if (pilot->getMoveRun() || (legStatus == LEG_STATUS_IMPAIRED_LEFT) || (legStatus == LEG_STATUS_IMPAIRED_RIGHT)) {
				pilot->setMoveStateGoal(MOVESTATE_FORWARD);
				return;
			}
		}
		if (hasTarget) {
			if ((path->numStepsWhenNotPaused > 0) && (path->curStep < path->numStepsWhenNotPaused)) {
				glm::vec3 wayPt = path->stepList[path->curStep].destination;

				float facingDelta = relFacingDelta(wayPt, targetPosition);
				float totalFireArc = getFireArc() + mc2::pilot::sanitizeTorsoLimit(static_cast<float>(dynamics.max.mech.torsoYaw));
				long moveStateGoal = pilot->getMoveStateGoal();
				if (moveStateGoal == MOVESTATE_FORWARD) {
					if (facingDelta > totalFireArc) {
						if ((180.0 - facingDelta) <= totalFireArc) {
							if (!pilot->getMoveTwisting()) {
								pilot->setMoveTwisting(true);
								pilot->setMoveStateGoal(MOVESTATE_REVERSE);
							}
						}
					}
					}
				else {
					if ((180.0 - facingDelta) > totalFireArc) {
						if (facingDelta <= totalFireArc) {
							if (!pilot->getMoveTwisting()) {
								pilot->setMoveTwisting(true);
								pilot->setMoveStateGoal(MOVESTATE_FORWARD);
							}
						}
					}
				}
			}
			}
		else
			pilot->setMoveStateGoal(MOVESTATE_FORWARD);
		}
	else if ((moveStateGoal != MOVESTATE_PIVOT_TARGET) && (moveStateGoal != MOVESTATE_PIVOT_FORWARD) && (moveStateGoal != MOVESTATE_PIVOT_REVERSE)) {
		if (!hasTarget && (path->numStepsWhenNotPaused == 0))
			pilot->setMoveStateGoal(MOVESTATE_FORWARD);
	}
}

float DistanceToWaypoint;

bool BattleMech::updateMovePath (float& newRotate, char& newThrottleSetting, long& newGestureStateGoal, long& newMoveState, long& minThrottle, long& maxThrottle, float &facingRotate) {

	DistanceToWaypoint = 9999.0;

	MovePathPtr path = pilot->getMovePath();
	TacticalOrderPtr curOrder = pilot->getCurTacOrder();

	bool allowedToRun = canRun() && pilot->getMoveRun();
	long curThrottleSetting = control.settings.mech.throttle;
	newThrottleSetting = curThrottleSetting;
	newRotate = 0.0;


	updateHustleTime();
	bool hustle = (lastHustleTime + 2.0) > scenarioTime;

	bool aheadOfPointVehicle = false;
	bool stopForPointVehicle = false;
	MoverPtr pointVehicle = pilot->getPoint();
	bool hasGroupMoveOrder = (curOrder->isGroupOrder() && curOrder->isMoveOrder());

	if (!allowedToRun && !hustle && pointVehicle && !pointVehicle->isDisabled() && (pointVehicle != this) && hasGroupMoveOrder) {
		MechWarriorPtr pointPilot = pointVehicle->getPilot();
		float pointDistanceFromGoal = pointPilot->getMoveDistanceLeft();
		float myDistanceFromGoal = pilot->getMoveDistanceLeft();
		aheadOfPointVehicle = (myDistanceFromGoal < pointDistanceFromGoal);
		if (aheadOfPointVehicle) {
			allowedToRun = false;
			if (getSpeedState() == SPEED_STATE_MOVING_FAST) {
				if (!pilot->isWaitingForPoint())
					pilot->setMoveWaitForPointTime(scenarioTime + 5.0);
				}
			else {
				if (pilot->getMoveWaitForPointTime() < scenarioTime) {
					stopForPointVehicle = true;
					pilot->pausePath(); //path->numSteps = 0;
					pilot->setMoveWaitForPointTime(999999.0);
				}
			}
			}
		else {
			pilot->setMoveWaitForPointTime(-1.0);
			if (!pilot->isYielding()) {
				pilot->resumePath();
			}
		}
		}
	else {
		pilot->setMoveWaitForPointTime(-1.0);
	}

	bool goalReached = false;
	
	if ((legStatus == LEG_STATUS_NORMAL) || (legStatus == LEG_STATUS_HURTING) || (legStatus == LEG_STATUS_IMPAIRED_LEFT) || (legStatus == LEG_STATUS_IMPAIRED_RIGHT)) {
		if (path->numSteps > 0) {
			if (path->curStep == path->numSteps)
				goalReached = true;
			else {
				glm::vec3 wayPt = path->stepList[path->curStep].destination;
				
				// Let's record our last valid position, in case we need to
				// crawl back from impassable terrain we get knocked onto.
				// Ultimately, this SHOULD NOT be necessary once we agree
				// on a new gesture/movement system... gd 6/2/97
				lastValidPosition = wayPt;

				float distanceFromWayPt = distanceFrom(wayPt);
				DistanceToWaypoint = distanceFromWayPt;

				//Calculate how far the mech will move this frame.
				// Vel is in m/s
				float vel = appearance->getVelocityMagnitude();
				float distanceThisFrame = vel * frameLength;

				float cushion = Mover::marginOfError[0];
				if (path->curStep == (path->numSteps - 1))
					cushion = Mover::marginOfError[1];

				if (cushion < distanceThisFrame)
				{
					cushion = distanceThisFrame;
				}

				if (distanceFromWayPt < cushion) {
					path->curStep++;
					pilot->setMoveTimeOfLastStep(scenarioTime);
					if (path->curStep < path->numSteps) {
						long curDir = path->stepList[path->curStep].direction;
						if (curDir > 7) {
							newGestureStateGoal = 6;
							return(false);
							}
						else
							wayPt = path->stepList[path->curStep].destination;
						}
					else
						goalReached = true;
					}
				else {
					long curDir = path->stepList[path->curStep].direction;
					if (curDir > 7) {
						newGestureStateGoal = 6;
						return(false);
					}
				}

				if (!goalReached) 
				{
					float relFacingToWayPt = relFacingTo(wayPt, MECH_BODY_LOCATION_LLEG);
					long moveState = pilot->getMoveState();
					long moveStateGoal = pilot->getMoveStateGoal();

					if (moveState == MOVESTATE_FORWARD) 
					{
						if (moveStateGoal == MOVESTATE_FORWARD) 
						{
							if (legStatus == LEG_STATUS_IMPAIRED_LEFT) 
							{
								newGestureStateGoal = MECH_STATE_LIMPING_LEFT;
							}
							else if (legStatus == LEG_STATUS_IMPAIRED_RIGHT) 
							{
								newGestureStateGoal = MECH_STATE_LIMPING_RIGHT;
							}
							else if (allowedToRun) 
							{
								newGestureStateGoal = MECH_STATE_RUNNING;
							}
							else
								newGestureStateGoal = MECH_STATE_WALKING;
							
							if ((relFacingToWayPt < -5.0) || (relFacingToWayPt > 5.0)) 
							{
								// We can and will shift facing to destination...
								// Don't know that we need to force walk to turn!!
								// -fs
								
								newRotate = -relFacingToWayPt; 								
								float maxRate = tonnageTurnRate[tonnage >= 110.0f ? 109 : (tonnage >= 0.0f ? static_cast<long>(tonnage) : 0)] * frameLength;
								if (fabs(newRotate) > maxRate) 
								{
									if (fabs(newRotate) < 50.0f)
										newThrottleSetting = 100.0f - fabs(newRotate);
									else
										newThrottleSetting = 0.0f;
									
									if (newRotate > 0.0)
										newRotate = maxRate;
									else
										newRotate = -maxRate;
								}
								else 
								{
									newThrottleSetting = pilot->calcMoveSpeedThrottle(getBodyState(), control.settings.mech.throttle);
								}
							}
							else
								newThrottleSetting = 100.0f;
						}
						else if (moveStateGoal == MOVESTATE_REVERSE) {
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_PIVOT_REVERSE;
							}
						else if (moveStateGoal == MOVESTATE_PIVOT_FORWARD) {
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_PIVOT_FORWARD;
							}
						else if (moveStateGoal == MOVESTATE_PIVOT_REVERSE) {
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_PIVOT_REVERSE;
							}
						else {
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_FORWARD /*MOVESTATE_STAND*/;
						}
					}
					else if (moveState == MOVESTATE_REVERSE) 
					{
						if (moveStateGoal == MOVESTATE_FORWARD) 
						{
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_PIVOT_FORWARD;
						}
						else if (moveStateGoal == MOVESTATE_REVERSE) 
						{
							newGestureStateGoal = MECH_STATE_REVERSE;
								
 							if (relFacingToWayPt < 0)
								newRotate = -(relFacingToWayPt + 180.0);
							else
								newRotate = -(relFacingToWayPt - 180.0);
								
							// We can and will shift facing to destination...
							// Don't know that we need to force walk to turn!!
							// -fs
								
							float maxRate = tonnageTurnRate[tonnage >= 110.0f ? 109 : (tonnage >= 0.0f ? static_cast<long>(tonnage) : 0)] * frameLength;
							if (fabs(newRotate) > maxRate) 
							{
								if (fabs(newRotate) < 50.0f)
									newThrottleSetting = 100.0f - fabs(newRotate);
								else
									newThrottleSetting = 0.0f;
								
								if (newRotate > 0.0)
									newRotate = maxRate;
								else
									newRotate = -maxRate;
							}
							else 
							{
								newThrottleSetting = pilot->calcMoveSpeedThrottle(getBodyState(), control.settings.mech.throttle);
							}
						}
						else if (moveStateGoal == MOVESTATE_PIVOT_FORWARD) 
						{
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_PIVOT_FORWARD;
						}
						else if (moveStateGoal == MOVESTATE_PIVOT_REVERSE) 
						{
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_PIVOT_REVERSE;
						}
						else 
						{
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_FORWARD /*MOVESTATE_STAND*/;
						}
					}
					else 
					{
						if ((moveStateGoal == MOVESTATE_FORWARD) || (moveStateGoal == MOVESTATE_PIVOT_FORWARD)) 
						{
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_PIVOT_FORWARD;
						}
						else if ((moveStateGoal == MOVESTATE_REVERSE) || (moveStateGoal == MOVESTATE_PIVOT_REVERSE)) 
						{
							pilot->pausePath(); //pilot->getMovePath()->numSteps = 0;
							newMoveState = MOVESTATE_PIVOT_REVERSE;
						}
					}
				}
			}
		}
		else 
		{
			newGestureStateGoal = MECH_STATE_STANDING;
		}
	}
	else 
	{
		newGestureStateGoal = MECH_STATE_STANDING;
	}

	if (goalReached) 
	{
		// Did we finish just a local part of a global path?
		if (pilot->getMovePathType() == MOVEPATH_COMPLEX) 
		{
			if (pilot->getMovePathGlobalStep() < (pilot->getMoveNumGlobalSteps() - 1)) 
			{
				goalReached = false;
			}
		}
		pilot->clearMovePath(0);
	}

	return(goalReached);
}

void BattleMech::setNextMovePath (char& newThrottleSetting, long& newGestureStateGoal) {


	glm::vec3 nextWayPoint;
	bool haveWayPoint = pilot->getNextWayPoint(nextWayPoint, true);
	if (haveWayPoint) {
		pilot->setMoveGoal(MOVEGOAL_LOCATION, &nextWayPoint);
		TacticalOrderPtr curTacOrder = pilot->getCurTacOrder();
		pilot->requestMovePath(curTacOrder->selectionIndex, MOVEPARAM_FACE_TARGET/*+MOVEPARAM_INIT*/, 1);
		}
	else {
		// This may be a hack--do we want to be able to follow moving
		// objects that we don't necessarily have tracked? We will
		// for now...
		//GameObjectPtr moveGoalObject = NULL;
		//long goalType = pilot->getMoveGoal(ORDER_CURRENT, NULL, &moveGoalObject);
		//pilot->setMoveGoal(ORDER_CURRENT, MOVEGOAL_NONE, NULL);
		pilot->clearMoveOrders();
		newGestureStateGoal = MECH_STATE_STANDING;
	}
}

void BattleMech::updateTorso (float newRotatePerSec)
{
	// The pilot owns the torso: the AI's aim-at-target and recentre-to-fire-arc logic would fight the twist input.
	if (mc2::pilot::isPossessed(this))
		return;

	float torsoRelFacing = 0.0;
	GameObjectPtr target = pilot->getCurrentTarget();
	rotateValues[0] = target ? relFacingTo(target->getPosition()) : 0.0;
	rotateValues[1] = torsoRotation;
	rotateValues[2] = newRotatePerSec;
	if (target)
		torsoRelFacing = relFacingTo(target->getPosition()) + torsoRotation + newRotatePerSec;
	else if (pilot->getCurTacOrder()->code == TACTICAL_ORDER_ATTACK_POINT)
		torsoRelFacing = relFacingTo(pilot->getAttackTargetPoint()) + torsoRotation + newRotatePerSec;
	else
		torsoRelFacing = torsoRotation;
	rotateValues[3] = torsoRelFacing;

	rotateValues[4] = torsoRelFacing;


	float fireArc = getFireArc();
	if ((torsoRelFacing < -fireArc) || (torsoRelFacing > fireArc)) 
	{
		float turnRate = -torsoRelFacing;
		rotateValues[5] = turnRate;
		float maxRate = static_cast<float>(dynamics.max.mech.torsoYawRate) * frameLength;
		if (fabs(turnRate) > maxRate) {
			if (turnRate < 0.0)
				turnRate = -maxRate;
			else
				turnRate = maxRate;
		}
		control.settings.mech.rotateTorso = turnRate;
	}
}

void BattleMech::setControlSettings (float& newRotate, char& newThrottleSetting, long& newGestureStateGoal, long& minThrottle, long& maxThrottle, float &facingRotate) {

	if (inJump && !appearance->isInJump()) {
		inJump = false;
		pilot->resumePath();
	}

	if (newGestureStateGoal == 6) {
		MovePathPtr path = pilot->getMovePath();
		pilot->pausePath(); //path->numSteps = 0;
		jumpGoal = path->stepList[path->curStep].destination;
		appearance->setJumpParameters(jumpGoal);
	}

	if (MPlayer && !MPlayer->isServer()) {
		if (statusChunk.jumpOrder && !inJump) {
			land->cellToWorld(statusChunk.targetCellRC[0], statusChunk.targetCellRC[1], jumpGoal);
			if (distanceFrom(jumpGoal) > 8.0) {
				newGestureStateGoal = 6;
				appearance->setJumpParameters(jumpGoal);
			}
		}
		}
	else {
		if (pilot->getCurTacOrder()->isJumpOrder() && !inJump) {
			const auto& wp = pilot->getCurTacOrder()->moveParams.wayPath.points;
			const glm::vec3 landing(wp[0], wp[1], wp[2]);
			int cellR = 0, cellC = 0;
			land->worldToCell(landing, cellR, cellC);
			if (!jumpTargetValid(true, GameMap->getPassable(cellR, cellC), position, landing, getJumpRange())) {
				// Out of range at takeoff (the queue's start point moved): refuse the launch and end the order without consuming a path step.
				pilot->getCurTacOrder()->setStage(3);
			}
			else {
				newGestureStateGoal = 6;
				jumpGoal = landing;
				appearance->setJumpParameters(jumpGoal);
			}
		}
	}

	if (newGestureStateGoal != -1) 
	{
		control.settings.mech.gestureGoal = newGestureStateGoal;
		switch (newGestureStateGoal) {
			case 6:
				if (!inJump && mc2_diag::tagRequested("PATH"))
					mc2::fmt::print_err("[JUMP_ORDER v1] event=executing part={} goal=({},{},{})\n",
						getPartId(), jumpGoal.x, jumpGoal.y, jumpGoal.z);
				control.settings.mech.throttle = 100.0f;
				inJump = true;
				break;
			case MECH_STATE_WALKING:
				if (newThrottleSetting != -1) {
					newThrottleSetting = static_cast<char>(std::clamp<long>(newThrottleSetting, minThrottle, maxThrottle));
					control.settings.mech.throttle = newThrottleSetting;
				}
				break;
			default:
				control.settings.mech.throttle = newThrottleSetting;
		}
	}

	if (newRotate != 0.0f)
		control.settings.mech.rotate = newRotate;
		
	if (facingRotate != 0.0f)
		control.settings.mech.facingRotate = facingRotate;
}

void BattleMech::startShutDown (void)
{
	appearance->setGesture(0);		//Force us to parked
	shutDownThisFrame = false;
	startUpThisFrame = false;
	setStatus(OBJECT_STATUS_SHUTDOWN);
	if (sensorSystem)
		sensorSystem->setShutdown(true);
}

// The possessed mech's control settings come from the pilot's held input instead of the path follower; everything after
// (velocity from the gesture, terrain height, dynamics clamps) is the stock code that runs for every mech.
bool BattleMech::updatePilotMovement (void) {

	if (!mc2::pilot::isPossessed(this))
		return false;

	pilot->pausePath();
	DistanceToWaypoint = 9999.0;
	if (mc2::pilot::takeJumpRequest(this) && canJump() && !inJump) {
		if (const auto goal = mc2::pilot::pickJump(this)) {   // the stock jump: updateJump() flies it and handles the landing
			const auto [gx, gy] = *goal;
			jumpGoal = glm::vec3(gx, gy, land->getTerrainElevation(glm::vec3(gx, gy, 0.0f)));
			appearance->setJumpParameters(jumpGoal);
			control.settings.mech.gestureGoal = 6;
			control.settings.mech.throttle = 100;
			control.settings.mech.rotate = 0.0f;
			inJump = true;
			return true;
		}
	}
	const long ton = tonnage >= 110.0f ? 109 : (tonnage >= 0.0f ? static_cast<long>(tonnage) : 0);
	const float torsoLimit = mc2::pilot::sanitizeTorsoLimit(static_cast<float>(dynamics.max.mech.torsoYaw));
	{
		static bool s_logged = false;
		const float rawLimit = static_cast<float>(dynamics.max.mech.torsoYaw);
		if (!s_logged && (torsoLimit != rawLimit || !std::isfinite(torsoRotation) || std::fabs(torsoRotation) > torsoLimit + 1.0f)) {
			s_logged = true;   // guarded assert: the sim should never hand the pilot a torso outside its limit; log the first time with the evidence
			mc2::fmt::print_out("[PILOT v1] event=torso_assert site=pilot_read part={} torso={} limitRaw={} limitUsed={} rate={} rotateTorso={} tonnage={}\n", getPartId(), torsoRotation, rawLimit, torsoLimit,
				static_cast<long>(dynamics.max.mech.torsoYawRate), control.settings.mech.rotateTorso, tonnage);
		}
	}
	torsoRotation = mc2::pilot::sanitizeTorso(torsoRotation, torsoLimit);   // a garbage torso angle sent the move heading and the camera elsewhere (Turkina, 12-20)
	const mc2::pilot::DriveOut out = mc2::pilot::driveStep(mc2::pilot::chassisTurnRate(tonnage), torsoLimit,
		static_cast<float>(dynamics.max.mech.torsoYawRate), torsoRotation, canRun(), frameLength);   // core +left; the camera yaw is -legsRotation + torsoRotation, so both inputs map to it with the signs below

	// rotate is signed like the AI path's (positive turns toward the right of the heading); the core's +1 is "turn left".
	NewRotation = out.rotate;
	control.settings.mech.gestureGoal = out.gesture;
	control.settings.mech.throttle = static_cast<char>(out.throttlePct);
	control.settings.mech.rotate = NewRotation;
	control.settings.mech.rotateTorso = out.rotateTorso;
	return true;
}

void BattleMech::updateMovement (void) {

	long minThrottle = 35;
	long maxThrottle = 100;

	NewRotation = 0.0;

	if (disableThisFrame) 
	{
		long fallGesture = RandomNumber(2) ? MECH_STATE_FALLEN_FORWARD : MECH_STATE_FALLEN_BACKWARD;
		if (hitFromBehindThisFrame)
			fallGesture = MECH_STATE_FALLEN_FORWARD;
		else if (hitFromFrontThisFrame)
			fallGesture = MECH_STATE_FALLEN_BACKWARD;
		appearance->setGestureGoal(fallGesture);
		disableThisFrame = false;
		shutDownThisFrame = false;
		startUpThisFrame = false;
		hitFromFrontThisFrame = false;
		hitFromBehindThisFrame = false;
		control.settings.mech.throttle = maxThrottle;
		return;
	}

	if (shutDownThisFrame) 
	{
		//Confusing, but is used to display the helicopter dust cloud.
		// Could also use as a fall dust cloud?  
		if (getMoveType() == MOVETYPE_AIR)
			appearance->playEjection();
			
 		appearance->setGestureGoal(MECH_STATE_PARKED);
		if ((scenarioTime > 8.0) || (getTeam() == Team::home))
		{
			if (getMoveType() != MOVETYPE_AIR)
				soundSystem->playDigitalSample(POWERDOWN_SFX,getPosition());
			else
				soundSystem->playDigitalSample(COPTER_POWERUP,getPosition());
		}

		shutDownThisFrame = false;
		startUpThisFrame = false;
		setStatus(OBJECT_STATUS_SHUTDOWN);
		control.settings.mech.throttle = maxThrottle;
		if (sensorSystem)
			sensorSystem->setShutdown(true);
		return;
	}

	long gID = appearance->getCurrentGestureId();
	if (pilot && pilot->getCurTacOrder()->code == TACTICAL_ORDER_POWERUP) {
		if (gID != 2)
			appearance->setGestureGoal(MECH_STATE_STANDING);
		else	//Otherwise, we were ordered to powerUp and we are.  Clear iT!!
			pilot->clearCurTacOrder();
	}

	if (startUpThisFrame) 
	{
		//Confusing, but is used to display the helicopter dust cloud.
		// Could also use as a fall dust cloud?  
		if (getMoveType() == MOVETYPE_AIR)
			appearance->playEjection();
			
		if (getMoveType() != MOVETYPE_AIR)
			soundSystem->playDigitalSample(POWERUP_SFX,getPosition());
		else
			soundSystem->playDigitalSample(COPTER_POWERDN,getPosition());

		startUpThisFrame = false;
		shutDownThisFrame = false;
		setStatus(OBJECT_STATUS_NORMAL);
		control.settings.mech.throttle = maxThrottle;
		if (useSound && !MPlayer && Team::home->isEnemy(getTeam()) && (getMoveType() != MOVETYPE_AIR))
			soundSystem->playBettySample(BETTY_POWERUP);
		if (sensorSystem)
			sensorSystem->setShutdown(false);
		return;
	}

	if ((status == OBJECT_STATUS_SHUTTING_DOWN) || 
		(status == OBJECT_STATUS_SHUTDOWN) || 
		(status == OBJECT_STATUS_DISABLED))
		return;

	if (isCaptured())
		return;

	if (engineBlowTime > -1.0)
		return;

	if (failedPilotingCheck && (getMoveType() != MOVETYPE_AIR)) {
		long fallGesture = RandomNumber(2) ? MECH_STATE_FALLEN_FORWARD : MECH_STATE_FALLEN_BACKWARD;
		if (hitFromBehindThisFrame)
			fallGesture = MECH_STATE_FALLEN_FORWARD;
		else if (hitFromFrontThisFrame)
			fallGesture = MECH_STATE_FALLEN_BACKWARD;
		appearance->setGestureGoal(fallGesture);
		failedPilotingCheck = false;
		control.settings.mech.throttle = maxThrottle;
		return;
	}

	if (updateJump())
		return;

	if (pivotTo())
		return;

	if (updatePilotMovement())
		return;

	float newRotate = 0.0;
	float facingRotate = 0.0f;
	long newGestureStateGoal = -1;
	long newMoveState = -1;
	char newThrottleSetting = -1;
	bool goalReached = false;

	goalReached = updateMovePath(newRotate, newThrottleSetting, newGestureStateGoal, newMoveState, minThrottle, maxThrottle, facingRotate);

	if (goalReached)
		setNextMovePath(newThrottleSetting, newGestureStateGoal);

	if (newMoveState != -1)
		pilot->setMoveState(newMoveState);

	setControlSettings(newRotate, newThrottleSetting, newGestureStateGoal, minThrottle, maxThrottle,facingRotate);
	
	updateMoveStateGoal();
	
	NewRotation = newRotate;
}


glm::vec3 BattleMech::getPositionFromHS (long nodeId)
{
	return(appearance->getWeaponNodePosition(nodeId));
}

#ifdef PROFILE
extern long srCtrlUpd;
extern long srApprUpd;
extern long srDyneUpd;
extern long srWeapUpd;
extern long srObjtUpd;
#endif


constexpr int JUMP_FX = 454;

void BattleMech::createJumpFX (void) {

#ifdef USE_JETS
	if (!jumpJets[0] && !jumpJets[1])
	{
		jumpJets[0] = reinterpret_cast<JetPtr>(createObject(JUMP_FX));
		jumpJets[0]->setOwner(this);
		
		jumpJets[1] = reinterpret_cast<JetPtr>(createObject(JUMP_FX));
		jumpJets[1]->setOwner(this);
		
	}
#endif
}	

void BattleMech::endJumpFX (void) {

#ifdef USE_JETS
	if (jumpJets[0] || jumpJets[1])
	{
		delete jumpJets[0];
		jumpJets[0] = nullptr;
		
		delete jumpJets[1];
		jumpJets[1] = nullptr;
	}
#endif
}	

glm::vec3 BattleMech::getJumpPosition (void) 
{
	glm::vec3 result;
	result.x = result.y = result.z = 0.0f;

	return result;
}	
