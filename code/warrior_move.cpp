// MechWarrior: move goals and waypoint paths, path calculation and the movement decision tree.
// Declared in the class headers; shared names in warrior_internal.h.
#include "unit_order_desk.h"
#include "warrior_internal.h"
#include "mc2fmt.h"
#include "mission.h"
#include "attack_goal_rules.h"
#include "brain_tactic_select.h"
#include "game_rules.h"
#include "Gates/gate_cold.h"
#include "../mclib/path_work.h"

namespace {
bool maneuverInCombat(Mover& mover, TacticalOrder& order, TacticType tactic, GameObject& threat, glm::vec3& goal) {
	if (tactic == TACTIC_NONE || tactic == TACTIC_STOP_AND_FIRE || tactic == TACTIC_TURRET || tactic == TACTIC_INDIRECT_FIRE)
		return false;
	ZoneScopedN("Warrior.CombatManeuver");
	const glm::vec3 here = mover.getPosition();
	const glm::vec3 threatPos = threat.getPosition();
	const glm::vec2 away = glm::vec2(here - threatPos);
	const float distance = glm::length(away) * metersPerWorldUnit;
	const float cell = Terrain::worldUnitsPerCell;
	const float stride = cell * (mover.getTonnage() <= 45.0f ? 4.0f : mover.getTonnage() >= 75.0f ? 2.0f : 3.0f);
	const float step = stride * metersPerWorldUnit;
	const float minimum = mover.getMinFireRange();
	const float maximum = mover.getMaxFireRange() - cell * metersPerWorldUnit;
	if (distance <= 0.0f || maximum <= minimum || distance > maximum + step)
		return false; // The stock pursuit handles long approaches.

	const bool hot = mc2::rules::current().heat != mc2::rules::kHeatOff && mover.isCombatHeatHigh();
	const float enemyRange = threat.isMover() ? static_cast<Mover&>(threat).getMaxFireRange() : maximum;
	float desired = mc2::attack_goal::maneuverRange(distance, mover.getOrderedFireRange(), minimum, maximum, enemyRange, step, hot);
	const glm::vec2 radial = glm::normalize(away);
	glm::vec2 tangent(-radial.y, radial.x);
	const glm::vec2 behind = -glm::vec2(threat.getRotationVector());
	const bool cover = tactic == TACTIC_HULL_DOWN;
	float lateral = 1.0f;
	switch (tactic) {
		case TACTIC_FLANK_LEFT: break;
		case TACTIC_FLANK_RIGHT: tangent = -tangent; break;
		case TACTIC_FLANK_REAR:
			if (glm::dot(tangent, behind) < 0.0f) tangent = -tangent;
			break;
		case TACTIC_PURSUE:
			desired = std::clamp(mover.getOrderedFireRange(), minimum, maximum);
			lateral = 0.0f;
			break;
		case TACTIC_JOUST:
			desired = std::clamp(distance + (hot ? step : -step), minimum, maximum);
			lateral = 0.25f;
			break;
		case TACTIC_FIGHTING_WITHDRAW:
			desired = std::clamp(distance + step, minimum, maximum);
			lateral = 0.0f;
			break;
		case TACTIC_HIT_AND_RUN:
			desired = std::clamp(mc2::attack_goal::hitAndRunRange(distance, mover.getOrderedFireRange(), step, hot), minimum, maximum);
			[[fallthrough]];
		case TACTIC_HULL_DOWN:
			if (mover.getWatchID() % 2 == 0) tangent = -tangent;
			break;
		default: return false;
	}
	const glm::vec3 threatEye = threat.getLOSPosition();
	const glm::vec3 ourEye = mover.getLOSPosition();
	const float eyeHeight = ourEye.z - here.z;
	const bool exposed = cover && Team::lineOfSight(threatEye, ourEye, threat.getTeamId(), mover.getAppearRadius());
	if (cover && hot && !exposed) {
		goal = here;
		return true;
	}

	const bool guard = order.code == TACTICAL_ORDER_GUARD;
	GameObjectPtr guarded = guard ? order.getTarget() : nullptr;
	const glm::vec3 guardPost = guarded ? guarded->getPosition() : order.attackParams.targetPoint;
	int row, col;
	mover.getCellPosition(row, col);
	auto* const map = GlobalMoveMap[mover.getMoveLevel()];
	const long area = map->calcArea(row, col);
	if (area < 0)
		return false;

	glm::vec3 groupGoals[MAX_MOVERGROUP_COUNT];
	int groupGoalCount = 0;
	if (auto* group = mover.getGroup()) {
		MoverPtr mates[MAX_MOVERGROUP_COUNT];
		const int numMates = group->getMovers(mates);
		for (int i = 0; i < numMates; ++i) {
			if (mates[i] != &mover && mates[i]->getPilot() && mates[i]->getPilot()->getMoveGlobalGoal(groupGoals[groupGoalCount]))
				++groupGoalCount;
		}
	}

	struct Candidate { glm::vec3 point; float rangeError, progress; bool firingLine, exposed; };
	Candidate candidates[8];
	int count = 0;
	for (int side : {1, 0, -1}) {
		for (int depth : {0, 1, -1}) {
			if (!side && !depth)
				continue;
			glm::vec3 point = here + glm::vec3(stride * (radial * static_cast<float>(depth) + tangent * static_cast<float>(side)), 0.0f);
			int r, c;
			land->worldToCell(point, r, c);
			if (!GameMap->inBounds(r, c) || GameMap->getOffMap(r, c) || GameMap->getCell(r, c)->getMover() ||
				GameMap->getPathlock(0, r, c) || map->calcArea(r, c) != area)
				continue;
			land->cellToWorld(r, c, point);
			if (!mover.canMoveHere(point) || (guard && glm::length(glm::vec2(point - guardPost)) * metersPerWorldUnit > 45.0f) ||
				(mover.moveRadius > 0.0f && glm::length(glm::vec2(point - mover.moveCenter)) * metersPerWorldUnit > mover.moveRadius))
				continue;
			const float range = glm::length(glm::vec2(point - threatPos)) * metersPerWorldUnit;
			if (range <= 0.0f || range < minimum || range > maximum)
				continue;
			point.z = land->getTerrainElevation(point);
			glm::vec3 eye = point;
			eye.z += eyeHeight;
			const bool canFire = Team::lineOfSight(eye, threatEye, mover.getTeamId(), threat.getAppearRadius());
			const bool canBeHit = !cover || Team::lineOfSight(threatEye, eye, threat.getTeamId(), mover.getAppearRadius());
			candidates[count++] = {point, std::abs(range - desired), glm::dot(glm::vec2(point - here), tangent) * metersPerWorldUnit, canFire, canBeHit};
		}
	}

	int best = -1;
	const bool canHold = (lateral == 0.0f || (tactic == TACTIC_FLANK_REAR && glm::dot(radial, behind) > 0.85f)) &&
		Team::lineOfSight(ourEye, threatEye, mover.getTeamId(), threat.getAppearRadius());
	float bestScore = canHold
		? mc2::attack_goal::maneuverScore(std::abs(distance - desired), 0.0f, step, true, true, false, hot, exposed)
		: -10000.0f;
	for (int i = 0; i < count; ++i) {
		const auto& candidate = candidates[i];
		bool peek = false;
		if (!candidate.exposed && !candidate.firingLine) {
			for (int j = 0; j < count; ++j) {
				if (candidates[j].firingLine && candidates[j].progress > candidate.progress &&
					glm::length(glm::vec2(candidates[j].point - candidate.point)) <= stride * 1.5f) {
					peek = true;
					break;
				}
			}
		}
		if (!candidate.firingLine && !((exposed || hot) && !candidate.exposed && peek))
			continue;
		float score = mc2::attack_goal::maneuverScore(candidate.rangeError, lateral * candidate.progress, step,
			candidate.firingLine, candidate.exposed, peek, hot, exposed);
		if (tactic == TACTIC_FLANK_REAR)
			score += step * (glm::dot(glm::normalize(glm::vec2(candidate.point - threatPos)), behind) - glm::dot(radial, behind));
		for (int j = 0; j < groupGoalCount; ++j) {
			if (glm::length(glm::vec2(candidate.point - groupGoals[j])) < 2.0f * cell)
				score -= 4.0f * step;
		}
		if (score <= bestScore)
			continue;
		best = i;
		bestScore = score;
	}
	goal = best < 0 ? here : candidates[best].point;
	return best >= 0 || canHold;
}
}


long MechWarrior::setMoveGoal (unsigned long type, glm::vec3* location, GameObjectPtr obj) {

	moveOrders.goalType = type;
	switch (type) {
		case MOVEGOAL_NONE:
			clearMoveGoal();
			break;
		case MOVEGOAL_LOCATION:
			if (location->z < -10.0)
				location->z = TerrainRuntime::groundElevation(*location);
			moveOrders.goalLocation = *location;
			moveOrders.goalObjectWID = 0;
			break;
		default:
			if (location->z < -10.0)
				location->z = TerrainRuntime::groundElevation(*location);
			moveOrders.goalLocation = *location;
			moveOrders.goalObjectWID = type;
			break;
	}
	return(NO_ERR);
}

unsigned long MechWarrior::getMoveGoal (glm::vec3* location, GameObjectPtr* obj) {

	if (obj)
		*obj = ObjectManager->getByWatchID(moveOrders.goalObjectWID);
	if (location)
		*location = moveOrders.goalLocation;
	return(moveOrders.goalType);
}

void MechWarrior::pausePath (void) {

	if (moveOrders.path[0])
		moveOrders.path[0]->numSteps = 0;
}

void MechWarrior::resumePath (void) {

	if (moveOrders.path[0])
		moveOrders.path[0]->numSteps = moveOrders.path[0]->numStepsWhenNotPaused;
}

void MechWarrior::rethinkPath (unsigned long strategy) {

	glm::vec3 nextWayPoint;
	bool haveWayPoint = getNextWayPoint(nextWayPoint, false);

	if (moveOrders.pathType == MOVEPATH_SIMPLE) {
		if (!haveWayPoint) {
			clearMoveOrders();
			if (curTacOrder.isMoveOrder() || curTacOrder.isWayPathOrder())
				clearCurTacOrder();
			triggerAlarm(PILOT_ALARM_NO_MOVEPATH, MOVEPATH_ERR_EARLY_STOP);
			}
		else {
			moveOrders.path[0]->numSteps = 0;
			unsigned long params = MOVEPARAM_RECALC | MOVEPARAM_AVOID_PATHLOCKS | MOVEPARAM_FACE_TARGET;
			if (curTacOrder.moveParams.jump)
				params |= MOVEPARAM_JUMP;
			requestMovePath(curTacOrder.selectionIndex, params, 2);
		}
		}
	else if (moveOrders.pathType == MOVEPATH_COMPLEX) {
		if (moveOrders.path[0]->globalStep == (moveOrders.numGlobalSteps - 1)) {
			if (!haveWayPoint) {
				clearMoveOrders();
				if (curTacOrder.isMoveOrder() || curTacOrder.isWayPathOrder())
					clearCurTacOrder();
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, MOVEPATH_ERR_EARLY_STOP);
			}
			}
		else {
				moveOrders.path[0]->numSteps = 0;
				unsigned long params = MOVEPARAM_RECALC | MOVEPARAM_AVOID_PATHLOCKS | MOVEPARAM_FACE_TARGET;
				if (curTacOrder.moveParams.jump)
					params |= MOVEPARAM_JUMP;
				requestMovePath(curTacOrder.selectionIndex, params, 3);
		}
	}
}

float MechWarrior::getMoveDistanceLeft (void) {

	float distanceLeft = 0.0;
	
	MovePathPtr curPath = moveOrders.path[0]; //getMovePath();
	if (curPath && (curPath->numStepsWhenNotPaused > 0)) {
		distanceLeft = curPath->getDistanceLeft(getVehicle()->getPosition());
		if (moveOrders.pathType == MOVEPATH_COMPLEX) {
			// Ultimately, we should have a pre-calced distanceToGoal field
			// for each door-to-door link which we can use as an estimate.
			// For now, we can just assume 100.0 meters per area...
			distanceLeft += static_cast<float>((moveOrders.globalPath[curPath->globalStep].costToGoal)); // ((moveOrders.numGlobalSteps - curPath->globalStep) * 50.0);
		}
	}
	return(distanceLeft);
}

bool MechWarrior::isJumping (glm::vec3* jumpGoal) {

	MoverPtr myVehicle = getVehicle();
	if (myVehicle)
		return(myVehicle->isJumping(jumpGoal));
	return(false);
}

MovePathPtr MechWarrior::getMovePath (void) {

	Assert((moveOrders.path[0] != nullptr) && (moveOrders.path[1] != nullptr), 0, " NULL move paths ");

	if (moveOrders.path[0]->numStepsWhenNotPaused == 0) {
		clearMovePath(0);
		MovePathPtr temp = moveOrders.path[0];
		moveOrders.path[0] = moveOrders.path[1];
		moveOrders.path[1] = temp;
		if (moveOrders.path[0]->numStepsWhenNotPaused > 0) {
			glm::vec3 goal;
			GameObjectPtr goalObject;
			unsigned long goalType = getMoveGoal(&goal, &goalObject);
			if (goalType == MOVEGOAL_NONE) {
				moveOrders.path[0]->numStepsWhenNotPaused = 0;
				return(moveOrders.path[0]);
			}

			GameObjectPtr target = nullptr;
			if (goalType > 0) {
				if (goalObject)
					target = goalObject;
				else
					target = ObjectManager->get(goalType);
				if (target)
					moveOrders.path[0]->target = target->getPosition();
				else {
					moveOrders.path[0]->numStepsWhenNotPaused = 0;
					return(moveOrders.path[0]);
				}
			}
	
			if (isYielding()) {
				moveOrders.yieldTime = scenarioTime + 1.5;
				moveOrders.path[0]->numSteps = 0;
				}
			else if (isWaitingForPoint()) {
				moveOrders.path[0]->numSteps = 0;
				}
			else {
				moveOrders.yieldTime = -1.0;
				moveOrders.yieldState = 0;
			}
			
			setMoveGoal((target ? target->getWatchID() : MOVEGOAL_LOCATION), &(moveOrders.path[0]->goal));
			if (moveOrders.path[0]->globalStep == (moveOrders.numGlobalSteps - 1)) {
					moveOrders.globalGoalLocation = moveOrders.path[0]->stepList[moveOrders.path[0]->numStepsWhenNotPaused - 1].destination;
					curTacOrder.setWayPoint(0, moveOrders.globalGoalLocation);
			}
		}
	}

	return(moveOrders.path[0]);
}

bool InitWayPath = true;

void MechWarrior::setMoveWayPath (WayPathPtr wayPath, bool patrol) {

	if (wayPath) {
		for (long curPt = 0; curPt < wayPath->numPoints; curPt++) {
			moveOrders.wayPath[curPt].x = wayPath->points[curPt * 3];
			moveOrders.wayPath[curPt].y = wayPath->points[curPt * 3 + 1];
			moveOrders.wayPath[curPt].z = wayPath->points[curPt * 3 + 2];
		}

		moveOrders.numWayPts = wayPath->numPoints;
		}
	else
		moveOrders.numWayPts = 0;
if (InitWayPath) {
	moveOrders.curWayPt = 0;	// really points to next way point
	if (patrol)
		moveOrders.curWayDir = 1;
	else
		moveOrders.curWayDir = 0;
}
}

void MechWarrior::addMoveWayPoint (glm::vec3 wayPt, bool patrol) {

	if (moveOrders.numWayPts < 0 || moveOrders.numWayPts >= MAX_WAYPTS)
		return;	// path full: drop extra waypoints
	moveOrders.wayPath[moveOrders.numWayPts] = wayPt;
	moveOrders.numWayPts++;
	if (moveOrders.numWayPts == 1) {
		if (patrol)
			moveOrders.curWayDir = 1;
		else
			moveOrders.curWayDir = 0;
	}
}

void MechWarrior::setMoveGlobalPath (GlobalPathStepPtr path, long numSteps) {

	if (numSteps > MAX_GLOBAL_PATH)
		Fatal(0, " Global Path Too Long ");

    ArrayCopy(moveOrders.globalPath, path, numSteps);
	moveOrders.numGlobalSteps = numSteps;
	moveOrders.curGlobalStep = 0;
}

long MechWarrior::calcMovePath (long selectionIndex, unsigned long moveParams) {

    mc2::sim::RouteExecution* route = nullptr;
    if (mission) if (auto* r = mission->ownedRoute(this)) {
        if (getOrderState() == ORDERSTATE_GENERAL && r->state == mc2::sim::RouteState::Active &&
            r->pendingSegment && !(moveParams & MOVEPARAM_ESCAPE_TILE)) {
            glm::vec3 goal;
            getMoveGoal(&goal);
            const auto& p = r->path.points[r->path.curPoint];
            if (r->pendingSegment->cursor == r->path.curPoint && r->pendingSegment->revision == r->revision &&
                goal.x == p.x && goal.y == p.y && goal.z == p.z) {
                if (!mission->routeMapsReady(this)) { r->awaitingMaps = true; return NO_ERR; }
                route = r;
                if (r->pendingSegment->reinit) {
                    moveParams |= MOVEPARAM_INIT;
                    r->pendingSegment->reinit = false;
                }
            }
        }
    }

    if (mission && mission->endedRouteOrder(this)) return NO_ERR;

	if (g_moveReconEnabled) g_moveRecon_calcMovePath_calls++;
	ZoneScopedN("GameLogic.Warrior.Path");

 	MoverPtr myVehicle = getVehicle();
	bool flying = (myVehicle->getMoveLevel() > 0);

    // Rejected mod move data can leave an incomplete map; the mover must stay put safely.
	long moveLevel = myVehicle->getMoveLevel();
	if (!GlobalMoveMap[moveLevel] || GlobalMoveMap[moveLevel]->badLoad
			|| !GlobalMoveMap[moveLevel]->areas) {
		return 0;
	}

    long pathNum = -1;
    struct Classify {
        MechWarrior* pilot;
        mc2::sim::RouteExecution* route;
        long& buffer;
        ~Classify() {
            if (!route || mission->ownedRoute(pilot) != route ||
                pilot->getOrderState() != ORDERSTATE_GENERAL || route->state != mc2::sim::RouteState::Active ||
                !route->pendingSegment || route->pendingSegment->cursor != route->path.curPoint ||
                route->pendingSegment->revision != route->revision || buffer < 0) return;
            const auto& p = route->path.points[route->path.curPoint];
            glm::vec3 goal(p.x, p.y, p.z);
            const bool accepted = (LastMoveCalcErr == NO_ERR && pilot->getMovePath(buffer)->numStepsWhenNotPaused > 0) ||
                pilot->getVehicle()->cellDistanceFrom(goal) == 0;
            route->pendingSegment.reset();
            mission->signalRoute(*route, accepted ? mc2::sim::RouteAction::PathAccepted : mc2::sim::RouteAction::Unreachable);
        }
    } classify{this, route, pathNum};
	glm::vec3 jumpGoal;
	bool jumping = isJumping(&jumpGoal);

	glm::vec3 start;
	if (jumping)
		start = jumpGoal;
	else
		start = myVehicle->getPosition();

	// If we're starting on a blocked cell, let's use our last valid
	// position as our start...
//***NOTE***:
//Does this hold up if we're on a cell that was just changed to impassable
//(e.g. on a bridge tile just blown?)?!
	if (!flying && !jumping) {
		int cellRow, cellCol;
		myVehicle->getCellPosition(cellRow, cellCol);
		if (!GameMap->getPassable(cellRow, cellCol))
			start = myVehicle->getLastValidPosition();
	}

	int posCellR, posCellC;
	land->worldToCell(start, posCellR, posCellC);
	long startArea = GlobalMoveMap[myVehicle->getMoveLevel()]->calcArea(posCellR, posCellC);

	bool escapeTile = ((moveParams & MOVEPARAM_ESCAPE_TILE) != 0);

	glm::vec3 goal;
	GameObjectPtr goalObject;
	unsigned long goalType = getMoveGoal(&goal, &goalObject);
	if (goalType == MOVEGOAL_NONE) {
		LastMoveCalcErr = MOVEPATH_ERR_NO_GOAL;
		triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
		return(LastMoveCalcErr);
	}

	GameObjectPtr target = nullptr;
	if (goalType > 0) {
		if (goalObject)
			target = goalObject;
		else
			target = ObjectManager->get(goalType);
		if (!target) {
			LastMoveCalcErr = MOVEPATH_ERR_GOALOBJ_DEAD;
			triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
			return(LastMoveCalcErr);
		}
	}


	if (moveParams & MOVEPARAM_INIT) {
		clearMovePath(1);
		moveOrders.pathType = MOVEPATH_UNDEFINED;
		moveOrders.numGlobalSteps = 0;
		moveOrders.originalGlobalGoal[0] = goal;
		if ((moveOrders.moveStateGoal == MOVESTATE_PIVOT_FORWARD) ||
			(moveOrders.moveStateGoal == MOVESTATE_PIVOT_REVERSE) ||
			(moveOrders.moveStateGoal == MOVESTATE_PIVOT_TARGET)) {
			moveOrders.moveState = MOVESTATE_FORWARD;
			moveOrders.moveStateGoal = MOVESTATE_FORWARD;
		}
		pathNum = 0;
	}

	bool yielding = isYielding();
  	if (moveParams & MOVEPARAM_RECALC) {
		if (target) {
			glm::vec3 pos = target->getPosition();
			setMoveGoal(target->getWatchID(), &pos, target);
			}
		else
			setMoveGoal(MOVEGOAL_LOCATION, &moveOrders.originalGlobalGoal[0]);
		goalType = getMoveGoal(&goal, &goalObject);
		for (long i = 0; i < 2; i++)
			clearMovePath(i);
		moveOrders.pathType = MOVEPATH_UNDEFINED;
		moveOrders.numGlobalSteps = 0;
		moveOrders.moveState = MOVESTATE_FORWARD;
		moveOrders.moveStateGoal = MOVESTATE_FORWARD;
		pathNum = 0;
	}

	if (goal.x < -666000.0)
		return(LastMoveCalcErr = NO_ERR);

	if (pathNum == -1) {
		if (moveOrders.path[0]->numStepsWhenNotPaused == 0)
			pathNum = 0;
		else
			pathNum = 1;
	}

	__int64 startTime = 0;
	if (moveOrders.pathType == MOVEPATH_UNDEFINED/*numGlobalSteps == 0*/) {
		// Must be a new move order, so let's first calc the actual
		// move goal...
		if (!escapeTile) {
			ZoneScopedN("Warrior.Path.Goal");
			long result = NO_ERR;
			if (underPlayerCommand() && (curTacOrder.code != TACTICAL_ORDER_NONE) && (curTacOrder.origin == ORDER_ORIGIN_PLAYER))
				moveParams |= MOVEPARAM_PLAYER;
			if (myVehicle->moveRadius > 0.0)
				result = myVehicle->calcMoveGoal(target, myVehicle->moveCenter, myVehicle->moveRadius, goal, selectionIndex, goal, lastGoalPathSize, lastGoalPath, moveParams);
			else
				result = myVehicle->calcMoveGoal(target, goal, -1.0, goal, selectionIndex, goal, lastGoalPathSize, lastGoalPath, moveParams);
			if (result != NO_ERR) {
				LastMoveCalcErr = MOVEPATH_ERR_NO_VALID_GOAL;
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
				return(LastMoveCalcErr);
			}
		}
		moveOrders.originalGlobalGoal[1] = goal;

		if (escapeTile) {
			Assert(pathNum == 0, pathNum, " Warrior.calcMovePath: escapePath should be pathNum 0 ");
			moveOrders.pathType = MOVEPATH_SIMPLE;
			
			myVehicle->updatePathLock(false);
			if ((curTacOrder.code == TACTICAL_ORDER_ATTACK_OBJECT) && (curTacOrder.attackParams.method == ATTACKMETHOD_RAMMING))
				RamObjectWID = curTacOrder.targetWID;
			else
				RamObjectWID = 0;
			GameObjectPtr ramObject = ObjectManager->getByWatchID(RamObjectWID);
			if (ramObject && ramObject->isMover())
				(static_cast<MoverPtr>(ramObject))->updatePathLock(false);
			if (myVehicle->getObjectClass() != ELEMENTAL)
				moveParams |= MOVEPARAM_AVOID_PATHLOCKS;
			glm::vec3 escapeGoal;
			long numSteps = myVehicle->calcEscapePath(moveOrders.path[pathNum], start, goal, nullptr, moveParams | MOVEPARAM_STATIONARY_MOVERS, escapeGoal);
			if (ramObject && ramObject->isMover())
				(static_cast<MoverPtr>(ramObject))->updatePathLock(true);
			myVehicle->updatePathLock(true);
			RamObjectWID = 0;

			if (numSteps > 0) {
				moveOrders.path[pathNum]->numSteps = numSteps;
				moveOrders.path[pathNum]->numStepsWhenNotPaused = numSteps;
				moveOrders.globalGoalLocation = moveOrders.path[pathNum]->stepList[numSteps - 1].destination;
				curTacOrder.setWayPoint(0, moveOrders.globalGoalLocation);
				if (target)
					moveOrders.path[pathNum]->target = target->getPosition();
				setMoveGoal((target ? target->getWatchID() : MOVEGOAL_LOCATION), &goal);
				moveOrders.nextUpdate = scenarioTime + MovementUpdateFrequency;

				if (pathNum == 0) {
					if (yielding) {
						moveOrders.yieldTime = scenarioTime + 1.5;
						moveOrders.path[pathNum]->numSteps = 0;
						}
					else if (isWaitingForPoint()) {
						moveOrders.path[pathNum]->numSteps = 0;
						}
					else {
						moveOrders.yieldTime = -1.0;
						moveOrders.yieldState = 0;
					}
				}
				LastMoveCalcErr = NO_ERR;
				}
			else {
				LastMoveCalcErr = MOVEPATH_ERR_LR_NOT_ENABLED;
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
			}
			return(LastMoveCalcErr);

		}

		bool faceTarget = (moveParams & MOVEPARAM_FACE_TARGET) != 0;
		if ((myVehicle->distanceFrom(goal) < Mover::marginOfError[1]) && !faceTarget) {
			clearMoveGoal();
			LastMoveCalcErr = MOVEPATH_ERR_ALREADY_THERE;
			triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
			return(LastMoveCalcErr);
		}

		// If the distance between the start and goal is within our "quickmove" range,
		// don't do any global pathfinding--do it all on one movemap. In other words,
		// make it a "simple" path. Also, if we're starting on a blocked tile (burnt
		// forest tile, for example), we'll want to do a quickmove, as well...
		int goalCellR, goalCellC;
		land->worldToCell(goal, goalCellR, goalCellC);

		bool doQuickMove = false;
		long rowDiff = goalCellR - posCellR;
		if (rowDiff < 0)
			rowDiff *= -1;
		if (rowDiff <= SimpleMovePathRange) {
			long colDiff = goalCellC - posCellC;
			if (colDiff < 0)
				colDiff *= -1;
			if (colDiff <= SimpleMovePathRange)
				doQuickMove = true;
		}

		bool startAreaOpen = (startArea >= 0) && (GlobalMoveMap[myVehicle->getMoveLevel()]->areas[startArea].open || GlobalMoveMap[myVehicle->getMoveLevel()]->areas[startArea].offMap);

		if (doQuickMove) {
			moveOrders.pathType = MOVEPATH_SIMPLE;

			myVehicle->updatePathLock(false);
			if ((curTacOrder.code == TACTICAL_ORDER_ATTACK_OBJECT) && (curTacOrder.attackParams.method == ATTACKMETHOD_RAMMING))
				RamObjectWID = curTacOrder.targetWID;
			else
				RamObjectWID = 0;
			GameObjectPtr ramObject = ObjectManager->getByWatchID(RamObjectWID);
			if (ramObject && ramObject->isMover())
				(static_cast<MoverPtr>(ramObject))->updatePathLock(false);
			if (myVehicle->getObjectClass() != ELEMENTAL)
				moveParams |= MOVEPARAM_AVOID_PATHLOCKS;
			long numSteps = myVehicle->calcMovePath(moveOrders.path[pathNum], MOVEPATH_SIMPLE, start, goal, nullptr, moveParams | MOVEPARAM_STATIONARY_MOVERS, false);   // a failed short search goes on to the global one; only the last leg may stop short of a crowded goal
			if (ramObject && ramObject->isMover())
				(static_cast<MoverPtr>(ramObject))->updatePathLock(true);
			myVehicle->updatePathLock(true);
			RamObjectWID = 0;

			bool foundPath = (numSteps > 0);
			if ((numSteps > 0) && (selectionIndex > 0)) {
				// We're supposed to stop early on this path...
				numSteps -= (selectionIndex / GroupMoveTrailLen[1] * GroupMoveTrailLen[0]);
				if (numSteps <= 0) {
					clearMoveOrders();
					LastMoveCalcErr = MOVEPATH_ERR_ALREADY_THERE;
					triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
					return(LastMoveCalcErr);
				}
			}
			if (numSteps > 0) {
				moveOrders.path[pathNum]->numSteps = numSteps;
				moveOrders.path[pathNum]->numStepsWhenNotPaused = numSteps;
				moveOrders.globalGoalLocation = moveOrders.path[pathNum]->stepList[numSteps - 1].destination;
				curTacOrder.setWayPoint(0, moveOrders.globalGoalLocation);
				if (target)
					moveOrders.path[pathNum]->target = target->getPosition();
				setMoveGoal((target ? target->getWatchID() : MOVEGOAL_LOCATION), &goal);
				moveOrders.nextUpdate  = scenarioTime + MovementUpdateFrequency;
				}
			else if (!foundPath && (startArea == -1)) {
				Assert(pathNum == 0, pathNum, " Warrior.calcMovePath: pathNum should be 0 ");
				// Starting on a non-area (i.e. bad:) tile, so try to find a SR escape
				// route to a cell that has a LR route to our desired goal (or is within
				// the same area as the goal's area)...
				TacticalOrder alarmTacOrder;
				alarmTacOrder.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_MOVETO_POINT, false);
				alarmTacOrder.setWayPoint(0, goal);
				alarmTacOrder.moveParams.escapeTile = true;
				alarmTacOrder.moveParams.wait = false;
				alarmTacOrder.moveParams.wayPath.mode[0] = (getMoveRun() ? TRAVEL_MODE_FAST : TRAVEL_MODE_SLOW);
				setAlarmTacOrder(alarmTacOrder, 255);
				LastMoveCalcErr = MOVEPATH_ERR_ESCAPING_TILE;
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
				return(LastMoveCalcErr);
				}
			else if (!foundPath/* && longRangeEnabled*/)
				doQuickMove = false;
			else {
				LastMoveCalcErr = MOVEPATH_ERR_LR_NOT_ENABLED;
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
				return(LastMoveCalcErr);
			}
		}

		if (!doQuickMove) {
			// The path must be a multi-part, or "complex", path that travels
			// across globalmap areas/doors...
			moveOrders.globalGoalLocation = goal;
			curTacOrder.setWayPoint(0, moveOrders.globalGoalLocation);

			long goalArea = GlobalMoveMap[myVehicle->getMoveLevel()]->calcArea(goalCellR, goalCellC);

			long numSteps = -1;
			if (startAreaOpen) {
				if (useGoalPlan)
					if (myVehicle->numFunctionalWeapons > 0)
						GlobalMoveMap[myVehicle->getMoveLevel()]->useClosedAreas = true;

				GlobalMoveMap[myVehicle->getMoveLevel()]->moverTeamID = myVehicle->getTeamId();
				startTime = GetCycles();
				if (GlobalMap::logEnabled) {
					static char s[256];
					mc2::fmt::to_buf(s, "[{:.2f}] calcPath: [{:05d}]{}", scenarioTime, mc2::fmt::as_i32(myVehicle->getPartId()), mc2::fmt::safe(myVehicle->getName()));
					GlobalMap::writeLog(s);
				}
				numSteps = GlobalMoveMap[myVehicle->getMoveLevel()]->calcPath(startArea,
																			  goalArea,
																			  moveOrders.globalPath,
																			  posCellR,
																			  posCellC,
																			  goalCellR,
																			  goalCellC);
				GlobalMoveMap[myVehicle->getMoveLevel()]->useClosedAreas = false;
			}
			if (numSteps == -1) {
				Assert(pathNum == 0, pathNum, " Warrior.calcMovePath: pathNum should be 0 ");
				// Starting on a non-area (i.e. bad:) tile, so try to find a SR escape
				// route to a cell that has a LR route to our desired goal (or is within
				// the same area as the goal's area)...
				TacticalOrder alarmTacOrder;
				alarmTacOrder.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_MOVETO_POINT, false);
				alarmTacOrder.setWayPoint(0, goal);
				alarmTacOrder.moveParams.escapeTile = true;
				alarmTacOrder.moveParams.wait = false;
				alarmTacOrder.moveParams.wayPath.mode[0] = (getMoveRun() ? TRAVEL_MODE_FAST : TRAVEL_MODE_SLOW);
				setAlarmTacOrder(alarmTacOrder, 255);
				LastMoveCalcErr = MOVEPATH_ERR_ESCAPING_TILE;
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
				return(LastMoveCalcErr);
/*				//-------------------------------------------------------------------
				// Starting on a blocked tile. For now, we simply go short-range move
				// straight toward the goal...
				clearMoveOrders();
				LastMoveCalcErr = MOVEPATH_ERR_LR_START_BLOCKED;
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
				return(LastMoveCalcErr);
*/				}
			else if (numSteps == 0) {
				clearMoveOrders();
				LastMoveCalcErr = MOVEPATH_ERR_LR_NO_PATH;
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
				if (moveParams & MOVEPARAM_RADIO_RESULT) {
					clearCurTacOrder();
					radioMessage(RADIO_MOVE_BLOCKED, true);
				}
				return(LastMoveCalcErr);
			}
			moveOrders.pathType = MOVEPATH_COMPLEX;
			moveOrders.numGlobalSteps = numSteps;
			moveOrders.curGlobalStep = 0;
		}
		}
	else if (moveOrders.pathType == MOVEPATH_COMPLEX) {
		moveOrders.curGlobalStep++;
		// A first leg retried after the unit was pushed out of its area: the route no longer starts here, plan it again.
		if (moveOrders.curGlobalStep == 0 && moveOrders.numGlobalSteps > 0 && startArea != moveOrders.globalPath[0].thruArea) {
			moveOrders.pathType = MOVEPATH_UNDEFINED;
			moveOrders.newGoal = true;
			moveOrders.nextUpdate = 0.0f;
			moveOrders.numGlobalSteps = moveOrders.curGlobalStep = 0;
			clearMovePath(0);
			clearMovePath(1);
			return(LastMoveCalcErr = NO_ERR);
		}
	}

	if (moveOrders.pathType == MOVEPATH_COMPLEX) {
		long curGlobalStep = moveOrders.curGlobalStep;
		long numGlobalSteps = moveOrders.numGlobalSteps;

		if (curGlobalStep == numGlobalSteps) {
			return(LastMoveCalcErr = NO_ERR);
		}

		// A loaded save is file content: a step or door outside the map drops the route and replans, like a truncated saved route.
		{
			const GlobalMapPtr doorMap = GlobalMoveMap[myVehicle->getMoveLevel()];
			const long doorLimit = doorMap->numDoors + NUM_DOOR_OFFSETS;   // the start and goal scratch doors are valid
			const auto doorBad = [&](long step) {
				const long door = moveOrders.globalPath[step].goalDoor;
				return door < 0 || door >= doorLimit;
			};
			const bool stepBad = curGlobalStep < 0 || numGlobalSteps > MAX_GLOBAL_PATH || curGlobalStep >= numGlobalSteps || doorBad(curGlobalStep)
				|| (curGlobalStep < (numGlobalSteps - 2) && doorBad(curGlobalStep + 1));
			if (stepBad) {
				moveOrders.pathType = MOVEPATH_UNDEFINED;
				moveOrders.newGoal = true;
				moveOrders.nextUpdate = 0.0f;
				moveOrders.numGlobalSteps = moveOrders.curGlobalStep = 0;
				clearMovePath(0);
				clearMovePath(1);
				return(LastMoveCalcErr = NO_ERR);
			}
		}

		// NEW: Now, our goal will be determined by our current global step in our global
		// path. Our moveOrders goal will contain our final goal of the entire global
		// path. Thus, our local (current) goal may not nec. be the same as our moveOrders
		// (final) goal...
		long prevThruArea = -1;
		long prevGoalDoor = -1;
		if ((curGlobalStep > 0) && (curGlobalStep < (numGlobalSteps - 1))) {
			GlobalPathStep prevGlobalStep = moveOrders.globalPath[curGlobalStep - 1];
			prevThruArea = moveOrders.globalPath[curGlobalStep - 1].thruArea;
			prevGoalDoor = moveOrders.globalPath[curGlobalStep - 1].goalDoor;
			land->cellToWorld(prevGlobalStep.goalCell[0], prevGlobalStep.goalCell[1], start);
		}

		GlobalPathStepPtr globalStep = &moveOrders.globalPath[curGlobalStep];
		GlobalMapDoorPtr globalDoor = &GlobalMoveMap[myVehicle->getMoveLevel()]->doors[globalStep->goalDoor];
		if (curGlobalStep < (numGlobalSteps - 1)) {
			const GlobalMapPtr globalMap = GlobalMoveMap[myVehicle->getMoveLevel()];
			const bool startOffMap = (startArea >= 0) && globalMap->areas[startArea].offMap;
			if (!globalDoor->open && mc2_diag::tagRequested("PATH")) {
				const GlobalMapAreaPtr doorAreas = globalMap->areas;
				const long door0 = globalDoor->area[0];
				const long door1 = globalDoor->area[1];
				mc2::fmt::print_err("[PATH v1] event=global_door_closed t={:.1f} wid={} name={} step={}/{} door={} team={} area0={} open0={} offmap0={} type0={} team0={} area1={} open1={} offmap1={} type1={} team1={} start_area={} blocked={}\n",
					scenarioTime, static_cast<long>(myVehicle->getWatchID()), mc2::fmt::safe(myVehicle->getName()), curGlobalStep, numGlobalSteps,
					static_cast<long>(globalStep->goalDoor), static_cast<long>(globalDoor->teamID),
					door0, doorAreas[door0].open ? 1 : 0, doorAreas[door0].offMap ? 1 : 0, static_cast<long>(std::to_underlying(doorAreas[door0].type)), static_cast<long>(doorAreas[door0].teamID),
					door1, doorAreas[door1].open ? 1 : 0, doorAreas[door1].offMap ? 1 : 0, static_cast<long>(std::to_underlying(doorAreas[door1].type)), static_cast<long>(doorAreas[door1].teamID),
					startArea, mc2::path_work::doorClosedForStep(curGlobalStep, globalDoor->open, startOffMap) ? 1 : 0);
			}
			if (mc2::path_work::doorClosedForStep(curGlobalStep, globalDoor->open, startOffMap)) {
				LastMoveCalcErr = MOVEPATH_ERR_LR_DOOR_CLOSED;
				setMoveWayPath(nullptr, 0);
				setMoveTimeOfLastStep(scenarioTime);
				setMoveGlobalPath(nullptr, 0);
				PathManager->request(this, selectionIndex, MOVEPARAM_RECALC + MOVEPARAM_FACE_TARGET, 19);
				triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
				return(LastMoveCalcErr);
			}
		}
		
		long numSteps = 0;
		if (curGlobalStep < (numGlobalSteps - 2)) {
			clearMovePath(pathNum);
			myVehicle->updatePathLock(false);
			if ((curTacOrder.code == TACTICAL_ORDER_ATTACK_OBJECT) && (curTacOrder.attackParams.method == ATTACKMETHOD_RAMMING))
				RamObjectWID = curTacOrder.targetWID;
			else
				RamObjectWID = 0;
			GameObjectPtr ramObject = ObjectManager->getByWatchID(RamObjectWID);
			if (ramObject && ramObject->isMover())
				(static_cast<MoverPtr>(ramObject))->updatePathLock(false);
			if (myVehicle->getObjectClass() != ELEMENTAL)
				moveParams |= MOVEPARAM_AVOID_PATHLOCKS;
			startTime = GetCycles();
			long thruArea[2] = {-1, -1};
			long goalDoor = -1;
			if (curGlobalStep == (numGlobalSteps - 2)) {
				// Second from last, so the actual goal cell instead of the door
				thruArea[0] = globalStep->thruArea;
				goalDoor = globalStep->goalDoor;
			}
			else {
				thruArea[0] = globalStep->thruArea;
				thruArea[1] = moveOrders.globalPath[curGlobalStep+1].thruArea;
				goalDoor = moveOrders.globalPath[curGlobalStep+1].goalDoor;
			}
			numSteps = myVehicle->calcMovePath(
                    moveOrders.path[pathNum], start, thruArea, goalDoor, moveOrders.globalGoalLocation, &goal, globalStep->goalCell, moveParams | MOVEPARAM_STATIONARY_MOVERS);
			if (ramObject && ramObject->isMover())
				(static_cast<MoverPtr>(ramObject))->updatePathLock(true);
			myVehicle->updatePathLock(true);
			RamObjectWID = 0;
			}
		else if (curGlobalStep == (numGlobalSteps - 2)) {
			clearMovePath(pathNum);
			goal = moveOrders.originalGlobalGoal[1];
			myVehicle->updatePathLock(false);
			if ((curTacOrder.code == TACTICAL_ORDER_ATTACK_OBJECT) && (curTacOrder.attackParams.method == ATTACKMETHOD_RAMMING))
				RamObjectWID = curTacOrder.targetWID;
			else
				RamObjectWID = 0;
			GameObjectPtr ramObject = ObjectManager->getByWatchID(RamObjectWID);
			if (ramObject && ramObject->isMover())
				(static_cast<MoverPtr>(ramObject))->updatePathLock(false);
			if (myVehicle->getObjectClass() != ELEMENTAL)
				moveParams |= MOVEPARAM_AVOID_PATHLOCKS;
			numSteps = myVehicle->calcMovePath(moveOrders.path[pathNum], MOVEPATH_COMPLEX, start, goal, globalStep->goalCell, moveParams | MOVEPARAM_STATIONARY_MOVERS);
			if (ramObject && ramObject->isMover())
				(static_cast<MoverPtr>(ramObject))->updatePathLock(true);
			myVehicle->updatePathLock(true);
			RamObjectWID = 0;
			if (numSteps > 0) {
				if (selectionIndex > 0) {
					// We're supposed to stop early on this path...
					numSteps -= (selectionIndex / GroupMoveTrailLen[1] * GroupMoveTrailLen[0]);
					if (numSteps <= 0) {
						clearMoveOrders();
						LastMoveCalcErr = MOVEPATH_ERR_ALREADY_THERE;
						triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
						return(LastMoveCalcErr);
					}
					if (pathNum == 0) {
						moveOrders.globalGoalLocation = moveOrders.path[pathNum]->stepList[numSteps - 1].destination;
						curTacOrder.setWayPoint(0, moveOrders.globalGoalLocation);
					}
				}
				curGlobalStep++;
			}
		}
		else if (curGlobalStep != (numGlobalSteps - 1))
			STOP((" Mechwarrior.calcMovePath: bad global step (%d/%d)", curGlobalStep, numGlobalSteps));

		if (numSteps > 0) {
			moveOrders.path[pathNum]->numSteps = numSteps;
			moveOrders.path[pathNum]->numStepsWhenNotPaused = numSteps;
			moveOrders.path[pathNum]->globalStep = curGlobalStep;
			if (pathNum == 0) {
				if (target)
					moveOrders.path[pathNum]->target = target->getPosition();
				setMoveGoal((target ? target->getWatchID() : MOVEGOAL_LOCATION), &goal);
			}
			}
		else if (curGlobalStep != (numGlobalSteps - 1)) {
			moveOrders.curGlobalStep--;
			if (numSteps == -999) {
				// Moving to a blocked door (all possible goal cells for the door are currently blocked).
				LastMoveCalcErr = MOVEPATH_ERR_LR_DOOR_BLOCKED;
				}
			else
				LastMoveCalcErr = MOVEPATH_ERR_LR_NO_SR_PATH;
			triggerAlarm(PILOT_ALARM_NO_MOVEPATH, LastMoveCalcErr);
			return(LastMoveCalcErr);
		}
		}
	else if ((moveOrders.pathType != MOVEPATH_SIMPLE) && (moveOrders.pathType != MOVEPATH_UNDEFINED))
		Fatal(0, " Bad Move Path Type ");

	if (pathNum == 0) {
		if (yielding) {
			moveOrders.yieldTime = scenarioTime + 1.5;
			moveOrders.path[pathNum]->numSteps = 0;
			}
		else if (isWaitingForPoint()) {
			moveOrders.path[pathNum]->numSteps = 0;
			}
		else {
			moveOrders.yieldTime = -1.0;
			moveOrders.yieldState = 0;
		}
	}

	return(LastMoveCalcErr = NO_ERR);
}

bool MechWarrior::getNextWayPoint (glm::vec3& nextPoint, bool incWayPoint) {

    if (mission) if (auto* r = mission->ownedRoute(this)) {
        if (getOrderState() == ORDERSTATE_GENERAL && std::to_underlying(curTacOrder.code) == static_cast<int>(r->kind)) {
            if (incWayPoint) mission->signalRoute(*r, mc2::sim::RouteAction::Arrived);
            if (r->terminal()) return false;
            const auto& p = r->path.points[r->path.curPoint];
            nextPoint = glm::vec3(p.x, p.y, p.z);
            if (incWayPoint) {
                setMoveRun(r->path.mode[r->path.curPoint] == mc2::sim::TravelMode::Fast);
                curTacOrder.moveParams.wayPath.curPoint = r->path.curPoint;
                r->pendingSegment = {r->path.curPoint, r->revision, true};
            }
            return true;
        }
    }
    if (mission && mission->endedRouteOrder(this)) return false;
	if (!curTacOrder.isWayPathOrder())
		return(false);

	// if curWayDir == 0, then the path is one-time only (loop through it once).
	// if curWayDir == 1, then loop through it forward. Once end is hit, loop back...
	// if curWayDir == -1, then loop through it backward. Once start is hit, loop forward...
	if (moveOrders.curWayDir == 0) {
		long nextWayPt = moveOrders.curWayPt + 1;
		if (nextWayPt < moveOrders.numWayPts)
			nextPoint = moveOrders.wayPath[nextWayPt];
		if (incWayPoint) {
			moveOrders.curWayPt = nextWayPt;
			if (curTacOrder.moveParams.wayPath.mode[nextWayPt] == TRAVEL_MODE_FAST)
				setMoveRun(true);
			else
				setMoveRun(false);
			curTacOrder.moveParams.wayPath.curPoint = nextWayPt;
			if (nextWayPt == moveOrders.numWayPts)
				curTacOrder.setStage(2);
		}
		if (nextWayPt == moveOrders.numWayPts)
			return(false);
		}
	else {
		long nextWayPt = 0;
		long nextWayDir = moveOrders.curWayDir;
		if (moveOrders.curWayDir == 1) {
			if (moveOrders.curWayPt == (moveOrders.numWayPts - 1)) {
				nextWayDir = -1;
				nextWayPt = moveOrders.numWayPts - 2;
				}
			else
				nextWayPt = moveOrders.curWayPt + 1;
			}
		else {
			if (moveOrders.curWayPt == 0) {
				nextWayDir = 1;
				nextWayPt = 1;
				}
			else
				nextWayPt = moveOrders.curWayPt - 1;
		}
		nextPoint = moveOrders.wayPath[nextWayPt];
		if (incWayPoint) {
			moveOrders.curWayDir = nextWayDir;
			moveOrders.curWayPt = nextWayPt;
			if (curTacOrder.moveParams.wayPath.mode[nextWayPt] == TRAVEL_MODE_FAST)
				setMoveRun(true);
			else
				setMoveRun(false);
			curTacOrder.moveParams.wayPath.curPoint = nextWayPt;
		}
	}
	return(true);
}


glm::vec3 MechWarrior::calcWithdrawGoal (float withdrawRange) {

	glm::vec3 escapeVector;

	return(getVehicle()->getPosition());
}

bool MechWarrior::movingOverBlownBridge (void) {

	if (getMovePath()) {
#ifdef USE_BRIDGES
		// If on a blown bridge, return true...
		MoverPtr myVehicle = getVehicle();
		long tileRow = 0, tileCol = 0, cellRow = 0, cellCol = 0;
		myVehicle->getTileCellPosition(tileRow, tileCol, cellRow, cellCol);
		long overlay = GameMap->getOverlayType(tileRow, tileCol);
		if (OverlayIsBridge[overlay]) {
			long bridgeArea = GlobalMoveMap->calcArea(tileRow, tileCol);
			if (GlobalMoveMap->isClosedArea(bridgeArea))
				return(true);
		}
		long bridgeArea = getMovePath()->crossesBridge(-1, 3);
		if (bridgeArea > -1)
			if (GlobalMoveMap->isClosedArea(bridgeArea))
				return(true);
		if (moveOrders.pathType == MOVEPATH_COMPLEX) {
			long curGlobalStep = moveOrders.curGlobalStep;
			long numGlobalSteps = moveOrders.numGlobalSteps;
			for (long i = curGlobalStep; i < numGlobalSteps; i++) {
				long thruArea = moveOrders.globalPath[i].thruArea;
				if (GlobalMoveMap->isBridgeArea(thruArea)) {
					if (GlobalMoveMap->isClosedArea(thruArea))
						return(true);
					}
				else
					return(false);
			}
		}
#endif
	}
	return(false);
}

bool MechWarrior::movementDecisionTree (void) {

	if (moveOrders.timeOfLastStep > -1.0) {
		if (moveOrders.timeOfLastStep < (scenarioTime - MoveTimeOut)) {
			clearMoveOrders();
			if (curTacOrder.isMoveOrder() || curTacOrder.isWayPathOrder()) {
				if (curTacOrder.time < (scenarioTime - MoveTimeOut)) {
					radioMessage(RADIO_MOVE_BLOCKED, true);
					clearCurTacOrder();
				}
			}
			triggerAlarm(PILOT_ALARM_NO_MOVEPATH, MOVEPATH_ERR_TIME_OUT);
		}
	}

	MoverPtr myVehicle = getVehicle();

	if (isYielding()) {
		if (getMoveYieldTime() < scenarioTime) {
			setMoveYieldTime(scenarioTime + MoveYieldTime);
			// For now, we'll use random chance to decide if we should recalc or not.
			// DEFINITELY use a smarter priority scheme before this thing ships :)
			bool onBlownBridge = false;
			MoverPtr myVehicle = getVehicle();
			int cellRow = 0, cellCol = 0;
			myVehicle->getCellPosition(cellRow, cellCol);
			#ifdef USE_OVERLAYS
			long overlay = GameMap->getOverlay(cellRow, cellCol);
			if (OverlayIsBridge[overlay]) {
				long bridgeArea = GlobalMoveMap->calcArea(tileRow, tileCol);
				if (GlobalMoveMap->isClosedArea(bridgeArea))
					onBlownBridge = true;
			}
			#endif
			bool reroute = onBlownBridge || (RandomNumber(100) < 75);
			if (getMovePath()) {
				long bridgeArea = getMovePath()->crossesBridge(-1, 3);
				if (bridgeArea > -1)
					reroute = reroute || movingOverBlownBridge();
			}
			if (reroute) {
				unsigned long params = MOVEPARAM_RECALC | MOVEPARAM_FACE_TARGET;
				if (curTacOrder.moveParams.jump)
					params |= MOVEPARAM_JUMP;
				requestMovePath(curTacOrder.selectionIndex, params, 4);
			}
		}
	}

	if (getMovePathType() == MOVEPATH_COMPLEX) {
		if (getMoveCurGlobalStep() < (getMoveNumGlobalSteps() - 1)) {
			if (moveOrders.path[1]->numStepsWhenNotPaused == 0) {
				// Currently, we don't have any paths queued up...
				if (!movePathRequest) {
					// And, we don't already have a request to fill the queue for this
					// complex path, so let's do it...
					TacticalOrderPtr curTacOrder = getCurTacOrder();
					unsigned long params = MOVEPARAM_FACE_TARGET;
					if (curTacOrder->moveParams.jump)
						params |= MOVEPARAM_JUMP;
					requestMovePath(curTacOrder->selectionIndex, params, 5);
				}
			}
		}
	}

	// Everything up to this point is done EVERY frame update. Now, see
	// if it's time to do the ugly stuff...
	if (movementUpdate > scenarioTime)
		return(true);

	movementUpdate = scenarioTime + MovementUpdateFrequency;


	if ((curTacOrder.code == TACTICAL_ORDER_NONE) || (curTacOrder.code == TACTICAL_ORDER_STOP)) {
		GameObjectPtr target = getLastTarget();
		if (target)
			setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
		return(true);
	}

	if (getVehicle()->attackRange == FIRERANGE_CURRENT)
		if (!curTacOrder.isMoveOrder() && (curTacOrder.code != TACTICAL_ORDER_CAPTURE)) {
			GameObjectPtr target = getLastTarget();
			if (target || isTurnOrder(curTacOrder))
				setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
			return(true);
		}

	GameObjectPtr goalObject = nullptr;
	unsigned long goalType = getMoveGoal(nullptr, &goalObject);
	const bool rangedPursuit = curTacOrder.code == TACTICAL_ORDER_ATTACK_OBJECT && curTacOrder.attackParams.pursue &&
		curTacOrder.attackParams.method == ATTACKMETHOD_RANGED;
	if (mc2::rules::current().combatMovement && myVehicle->isMech() && myVehicle->canMove() &&
		(rangedPursuit || curTacOrder.code == TACTICAL_ORDER_GUARD) &&
		mc2::gate::get<"MC2_TACTIC_WEIGHTS">() && !curTacOrder.moveParams.jump &&
		!isYielding() && !isJumping() && !getMoveTwisting() && !getMovePathRequest() &&
		getMovePath()->numStepsWhenNotPaused == 0 && goalType != MOVEGOAL_LOCATION) {
		GameObjectPtr threat = getCurrentTarget();
		glm::vec3 goal;
		if (threat && threat->getExists() && !threat->isDisabled() && !threat->isDestroyed() && myVehicle->isEnemy(threat->getTeam())) {
			TacticType tactic = curTacOrder.attackParams.tactic;
			if (tactic == TACTIC_NONE) {
				static const uint32_t missionSeed = [] {
					const std::string seed = mc2::gate::str<"MC2_BRAIN_MISSION_SEED">();
					return seed.empty() ? 0xDEADBEEFu : static_cast<uint32_t>(std::strtoul(seed.c_str(), nullptr, 0));
				}();
				const float* weights = brainRuntime && (brainRuntime->weightsNormalized || hasTacticWeights(brainRuntime->tacticWeights))
					? brainRuntime->tacticWeights : kDefaultCombatTacticWeights;
				float effective[NUM_TACTICS] = {};
				const TeamPtr myTeam = getTeam();   // ACCESS-12 EnemyAggression assist: hostile pilots only
				const float aggressionScale = Team::home && myTeam && myTeam->isEnemy(Team::home) ? mc2::rules::assistAggressionScale(mc2::rules::current().enemyAggression) : 1.0f;
				applyPilotModulation(weights, effective, NUM_TACTICS, static_cast<unsigned char>(skills[MWS_GUNNERY]),
					static_cast<unsigned char>(aggressiveness), static_cast<unsigned char>(courage), aggressionScale);
				tactic = static_cast<TacticType>(selectTactic(effective, NUM_TACTICS,
					tacticWang(static_cast<int>(vehicleWID), static_cast<uint32_t>(threat->getWatchID()), missionSeed)));
				if (brainRuntime) brainRuntime->selectedTactic = tactic;
				if (mc2_diag::tagRequested("BRAIN_TACTIC_SELECT"))
					mc2::fmt::print_err("[BRAIN_TACTIC_SELECT] wid={} tactic={}\n", vehicleWID, tacticName(tactic));
				if (tactic == TACTIC_STOP_AND_FIRE || tactic == TACTIC_TURRET)
					curTacOrder.attackParams.tactic = tactic;
			}
			if (maneuverInCombat(*myVehicle, curTacOrder, tactic, *threat, goal)) {
				movementUpdate = scenarioTime + (myVehicle->getTonnage() >= 75.0f ? 4.0f : 2.0f);
				if (goal == myVehicle->getPosition()) {
					setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
					return true;
				}
				setMoveGoal(MOVEGOAL_LOCATION, &goal);
				requestMovePath(curTacOrder.selectionIndex, MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET | MOVEPARAM_EXACT_GOAL, 10);
				return true;
			}
		}
	}

	if (goalType == MOVEGOAL_NONE) {
        if (mission) if (auto* r = mission->ownedRoute(this)) {
            if (getOrderState() == ORDERSTATE_GENERAL && r->state == mc2::sim::RouteState::Active && !r->pendingSegment)
                mission->dispatchOwnedRoute(this, *r);
        }
		if (curTacOrder.code == TACTICAL_ORDER_WITHDRAW) {
			glm::vec3 escapeGoal = calcWithdrawGoal();
			setMoveGoal(MOVEGOAL_LOCATION, &escapeGoal);
			unsigned long params = MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET;
			if (curTacOrder.moveParams.jump)
				params |= MOVEPARAM_JUMP;
			requestMovePath(curTacOrder.selectionIndex, params, 6);
			}
		else if (curTacOrder.code == TACTICAL_ORDER_MOVETO_POINT) {
			long msg;
			{ mc2::order_desk::WriterScope door_(mc2::order_desk::OrderWriter::Reissue); curTacOrder.execute(this, msg); }
			}
		else if ((curTacOrder.code == TACTICAL_ORDER_MOVETO_OBJECT) || (curTacOrder.code == TACTICAL_ORDER_CAPTURE)) {
			GameObjectPtr moveTarget = curTacOrder.getTarget();
			glm::vec3 targetPos = moveTarget->getPosition();
			if (moveTarget->isMover())
				targetPos = moveTarget->getPosition();
			else {
				// If not a mover, then pick an open cell adjacent
				// to it. If it happens to be adjacent to blocked
				// cells, this could be off...
				if (moveTarget->isBuilding()) {
					BuildingPtr building = static_cast<BuildingPtr>(moveTarget);
					long goalRow = 0, goalCol = 0;
					bool foundGoal = building->calcAdjacentAreaCell(getVehicle()->moveLevel, -1, goalRow, goalCol);
					if (foundGoal)
						land->cellToWorld(goalRow, goalCol, targetPos);
					else {
						glm::vec3 objectPos = moveTarget->getPosition();
						targetPos = getVehicle()->calcOffsetMoveGoal(objectPos);
					}
					}
				else {
					glm::vec3 objectPos = moveTarget->getPosition();
					targetPos = getVehicle()->calcOffsetMoveGoal(objectPos);
				}
			}
			setMoveGoal(moveTarget->getWatchID(), &targetPos, moveTarget);
			unsigned long params = MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET;
			if (curTacOrder.moveParams.jump)
				params |= MOVEPARAM_JUMP;
			if (!moveTarget->isMover())
				requestMovePath(curTacOrder.selectionIndex, params | MOVEPARAM_STEP_ADJACENT_TARGET, 7);
			else
				requestMovePath(curTacOrder.selectionIndex, params, 8);
			}
		else if (curTacOrder.isCombatOrder()) {
			glm::vec3 targetPosition;
			GameObjectPtr target = getCurrentTarget();
			if (target)
				targetPosition = target->getPosition();
			else if (curTacOrder.code == TACTICAL_ORDER_ATTACK_POINT)
				targetPosition = getAttackTargetPoint();
			else
				return(true);
			if (curTacOrder.attackParams.method == ATTACKMETHOD_RAMMING) {
				glm::vec3 pos = target->getPosition();
				setMoveGoal(target->getWatchID(), &pos, target);
				unsigned long params = MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET;
				if (curTacOrder.moveParams.jump)
					params |= MOVEPARAM_JUMP;
				requestMovePath(curTacOrder.selectionIndex, params, 9);
				}
			else if (/*!getAttackPursuit() && */!curTacOrder.attackParams.pursue)
				setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
			else {
				bool recalcPath = false;
				unsigned long moveParams = MOVEPARAM_NONE;

				// We will want to re-evaluate optimal range if our optimal range
				// has changed...
				if (target && target->isMover())
					if ((static_cast<MoverPtr>(target))->getLastWeaponEffectivenessCalc() > myVehicle->getLastOptimalRangeCalc())
						if (myVehicle->calcFireRanges()) {
							recalcPath = true;
							moveParams = MOVEPARAM_SOMEWHERE_ELSE;
						}

				float distanceToTarget = myVehicle->distanceFrom(targetPosition);
				float desiredAttackRange = myVehicle->getOrderedFireRange();
				float attackRangeDelta = distanceToTarget - desiredAttackRange;
				float recalcDelta = Terrain::worldUnitsPerVertex * metersPerWorldUnit;
				if ((curTacOrder.attackParams.tactic != TACTIC_STOP_AND_FIRE) && (curTacOrder.attackParams.tactic != TACTIC_TURRET) && ((attackRangeDelta > recalcDelta) || (attackRangeDelta < -recalcDelta))) {
					recalcPath = true;
					moveParams = mc2::attack_goal::forceNewCell(attackRangeDelta, weaponsStatusResult >= 0) ? MOVEPARAM_SOMEWHERE_ELSE : MOVEPARAM_NONE;
					}
				else if ((curTacOrder.attackParams.tactic != TACTIC_TURRET) && (weaponsStatusResult == WEAPONS_STATUS_OUT_OF_RANGE)) {
					recalcPath = true;
					moveParams = MOVEPARAM_SOMEWHERE_ELSE;
					}
				else if (weaponsStatusResult >= 0) {
					long numWeaponsNotReady = 0;
					long numWeaponsOutOfAmmo = 0;
					long numWeaponsOutOfRange = 0;
					long numWeaponsNotLocked = 0;
					long numWeaponsNoChance = 0;
					long numWeaponsTooHot = 0;
					for (long i = 0; i < myVehicle->numWeapons; i++) {
						if (weaponsStatus[i] == WEAPON_STATUS_NOT_READY)
							numWeaponsNotReady++;
						if (weaponsStatus[i] == WEAPON_STATUS_OUT_OF_AMMO)
							numWeaponsOutOfAmmo++;
						if (weaponsStatus[i] == WEAPON_STATUS_OUT_OF_RANGE)
							numWeaponsOutOfRange++;
						if (weaponsStatus[i] == WEAPON_STATUS_NOT_LOCKED)
							numWeaponsNotLocked++;
						if (weaponsStatus[i] == WEAPON_STATUS_NO_CHANCE)
							numWeaponsNoChance++;
						if (weaponsStatus[i] == WEAPON_STATUS_TOO_HOT)
							numWeaponsTooHot++;
					}
					switch (myVehicle->getObjectClass()) {
						case BATTLEMECH:
							if (weaponsStatusResult == 0) {
								if ((target && !myVehicle->lineOfSight(target)) ||
									(!target && !myVehicle->lineOfSight(targetPosition))) {
										recalcPath = true;
										moveParams = MOVEPARAM_SOMEWHERE_ELSE;
									}
								else if ((numWeaponsNotReady > 0) || (numWeaponsNotLocked > 0) || (numWeaponsTooHot > 0)) {
									if ((getMovePath()->numSteps == 0) && !getMoveTwisting())
										setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
									}
								else {
									recalcPath = true;
									moveParams = MOVEPARAM_SOMEWHERE_ELSE;
								}
							}
							break;
						case GROUNDVEHICLE:
							if (weaponsStatusResult == 0) {
								if ((target && !myVehicle->lineOfSight(target)) ||
									(!target && !myVehicle->lineOfSight(targetPosition))) {
										recalcPath = true;
										moveParams = MOVEPARAM_SOMEWHERE_ELSE;
									}
								else if (numWeaponsNotReady == 0) {
									if ((numWeaponsNotLocked > 0) || (numWeaponsTooHot > 0)) {
										if ((getMovePath()->numSteps == 0) && !getMoveTwisting())
											setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
										}
									else {
										recalcPath = true;
										moveParams = MOVEPARAM_SOMEWHERE_ELSE;
									}
								}
                            }
							break;
						case ELEMENTAL:
							if (weaponsStatusResult == 0) {
								if (numWeaponsNotReady == 0) {
									if ((numWeaponsNotLocked > 0) || (numWeaponsTooHot > 0)) {
										if ((getMovePath()->numSteps == 0) && !getMoveTwisting())
											setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
										}
									else {
										recalcPath = true;
										moveParams = MOVEPARAM_SOMEWHERE_ELSE;
									}
								}
                            }
							break;
					}
				}
				if (!recalcPath && (curTacOrder.attackParams.tactic != TACTIC_STOP_AND_FIRE))
					if (keepMoving && curTacOrder.moveParams.keepMoving)
						if (RandomNumber(100) < 60) {
							recalcPath = true;
							moveParams = MOVEPARAM_SOMEWHERE_ELSE + MOVEPARAM_RANDOM_OPTIMAL;
						}
				if (recalcPath && mc2_diag::tagRequested("ATTACK_RANGE"))
					mc2::fmt::print_err("[ATTACK_RANGE v1] t={:.1f} wid={} name={} home={} dist={:.0f} desired={:.0f} situation={:.0f} min={:.0f} opt={:.0f} max={:.0f} wsr={} code={} range={}\n",
						scenarioTime, static_cast<long>(myVehicle->getWatchID()), mc2::fmt::safe(myVehicle->getName()), myVehicle->getTeam() == Team::home ? 1 : 0, distanceToTarget, desiredAttackRange,
						getSituationFireRange(), myVehicle->getMinFireRange(), myVehicle->getOptimalFireRange(), myVehicle->getMaxFireRange(),
						weaponsStatusResult, static_cast<int>(curTacOrder.code), static_cast<int>(curTacOrder.attackParams.range));
				if (recalcPath && (curTacOrder.attackParams.tactic != TACTIC_TURRET)) {
					if (target) {
						setMoveGoal(target->getWatchID(), &targetPosition, target);
						if (curTacOrder.moveParams.jump)
							moveParams |= MOVEPARAM_JUMP;
						requestMovePath(curTacOrder.selectionIndex, moveParams | MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET, 10);
						}
					else {
						setMoveGoal(MOVEGOAL_LOCATION, &targetPosition);
						unsigned long params = MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET;
						if (curTacOrder.moveParams.jump)
							params |= MOVEPARAM_JUMP;
						requestMovePath(curTacOrder.selectionIndex, params, 11);
					}
				}
			}
			}
		else {
			GameObjectPtr target = getLastTarget();
			if (target)
				setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
		}
		}
	else if (goalType == MOVEGOAL_LOCATION) {
		if (!isYielding() && !isJumping() && !getMoveTwisting() && !isWaitingForPoint() && (getMovePath()->numSteps == 0)) {
			// We may be so close that we don't need a move
			// path...
			if (!getMovePathRequest()) {
				unsigned long params = MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET;
				if (curTacOrder.moveParams.jump)
					params |= MOVEPARAM_JUMP;
				requestMovePath(curTacOrder.selectionIndex, params, 12);
			}
		}
		}
	else {
		if (goalObject) {
			// We may want to call a modified orderMoveToObject routine (but,
			// we don't want to play with the tacOrders)...
			glm::vec3 targetPos = goalObject->getPosition();
			if (!curTacOrder.isCombatOrder()) {
				if (distance_from(targetPos, moveOrders.goalObjectPosition) > 50.0) {
					glm::vec3 pos = goalObject->getPosition();
					setMoveGoal(goalObject->getWatchID(), &pos, goalObject);
					unsigned long params = MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET;
					if (curTacOrder.moveParams.jump)
						params |= MOVEPARAM_JUMP;
					requestMovePath(curTacOrder.selectionIndex, params, 13);
					if (getMovePathRequest())
						moveOrders.goalObjectPosition = targetPos;
					}
				else if (getMovePath()->numStepsWhenNotPaused == 0) {
					glm::vec3 pos = goalObject->getPosition();
					setMoveGoal(goalObject->getWatchID(), &pos, goalObject);
					unsigned long params = MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET;
					if (curTacOrder.moveParams.jump)
						params |= MOVEPARAM_JUMP;
					requestMovePath(curTacOrder.selectionIndex, params, 13);
				}
				}
			else {
				GameObjectPtr target = getCurrentTarget();
				if (target && (target == goalObject) && getAttackPursuit()) {
					bool recalcPath = false;
					unsigned long moveParams = MOVEPARAM_NONE;

					// We will want to re-evaluate optimal range if our optimal range
					// has changed...
					if (target->isMover()) {
						if ((static_cast<MoverPtr>(target))->getLastWeaponEffectivenessCalc() > myVehicle->getLastOptimalRangeCalc())
							if (myVehicle->calcFireRanges()) {
								recalcPath = true;
								moveParams = MOVEPARAM_SOMEWHERE_ELSE;
							}
						}
					else {
						if (getMovePath()->numSteps > 0)
							return(true);
					}

					float distanceToTarget = myVehicle->distanceFrom(target->getPosition());
					float desiredAttackRange = myVehicle->getOrderedFireRange();
					float attackRangeDelta = distanceToTarget - desiredAttackRange;
					float recalcDelta = Terrain::worldUnitsPerVertex * metersPerWorldUnit;
					if ((curTacOrder.attackParams.tactic != TACTIC_STOP_AND_FIRE) && (curTacOrder.attackParams.tactic != TACTIC_TURRET) && ((attackRangeDelta > recalcDelta) || (attackRangeDelta < -recalcDelta))) {
						recalcPath = true;
						moveParams = MOVEPARAM_SOMEWHERE_ELSE;
						}
					else if ((curTacOrder.attackParams.tactic != TACTIC_TURRET) && (weaponsStatusResult == WEAPONS_STATUS_OUT_OF_RANGE)) {
						recalcPath = true;
						moveParams = MOVEPARAM_SOMEWHERE_ELSE;
						}
					else if (weaponsStatusResult >= 0) {
						long numWeaponsNotReady = 0;
						long numWeaponsOutOfRange = 0;
						long numWeaponsOutOfAmmo = 0;
						long numWeaponsNotLocked = 0;
						long numWeaponsNoChance = 0;
						long numWeaponsTooHot = 0;
						for (long i = 0; i < myVehicle->numWeapons; i++) {
							if (weaponsStatus[i] == WEAPON_STATUS_NOT_READY)
								numWeaponsNotReady++;
							if (weaponsStatus[i] == WEAPON_STATUS_OUT_OF_AMMO)
								numWeaponsOutOfAmmo++;
							if (weaponsStatus[i] == WEAPON_STATUS_OUT_OF_RANGE)
								numWeaponsOutOfRange++;
							if (weaponsStatus[i] == WEAPON_STATUS_NOT_LOCKED)
								numWeaponsNotLocked++;
							if (weaponsStatus[i] == WEAPON_STATUS_NO_CHANCE)
								numWeaponsNoChance++;
							if (weaponsStatus[i] == WEAPON_STATUS_TOO_HOT)
								numWeaponsTooHot++;
						}
						switch (myVehicle->getObjectClass()) {
							case BATTLEMECH:
								if (weaponsStatusResult == 0) {
									if (!myVehicle->lineOfSight(target)) {
										recalcPath = true;
										moveParams = MOVEPARAM_SOMEWHERE_ELSE;
										}
									else if ((numWeaponsNotReady > 0) || (numWeaponsTooHot > 0) || (numWeaponsNotLocked > 0)) {
										// If we already have a path, don't pivot, finish the move...
										if ((getMovePath()->numSteps == 0) && !getMoveTwisting())
											setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
										}
									else {
										recalcPath = true;
										moveParams = MOVEPARAM_SOMEWHERE_ELSE;
									}
								}
								break;
							case GROUNDVEHICLE:
								if (weaponsStatusResult == 0) {
									if (!myVehicle->lineOfSight(target)) {
										recalcPath = true;
										moveParams = MOVEPARAM_SOMEWHERE_ELSE;
										}
									else if (numWeaponsNotReady == 0) {
										if ((numWeaponsNotLocked > 0) || (numWeaponsTooHot > 0)) {
											if ((getMovePath()->numSteps == 0) && !getMoveTwisting())
												setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
											}
										else {
											recalcPath = true;
											moveParams = MOVEPARAM_STEP_TOWARD_TARGET;
										}
									}
                                }
								break;
							case ELEMENTAL:
								if (weaponsStatusResult == 0) {
									if (numWeaponsNotReady == 0) {
										if ((numWeaponsNotLocked > 0) || (numWeaponsTooHot > 0)) {
											if ((getMovePath()->numSteps == 0) && !getMoveTwisting())
												setMoveStateGoal(MOVESTATE_PIVOT_TARGET);
											}
										else {
											recalcPath = true;
											moveParams = MOVEPARAM_SOMEWHERE_ELSE;
										}
									}
                                }
								break;
						}
					}
					if (!recalcPath && (curTacOrder.attackParams.tactic != TACTIC_STOP_AND_FIRE))
						if (keepMoving && curTacOrder.moveParams.keepMoving)
							if (RandomNumber(100) < 60) {
								recalcPath = true;
								moveParams = MOVEPARAM_SOMEWHERE_ELSE + MOVEPARAM_RANDOM_OPTIMAL;
							}
					if (recalcPath && (curTacOrder.attackParams.tactic != TACTIC_TURRET)) {
						glm::vec3 pos = target->getPosition();
						setMoveGoal(target->getWatchID(), &pos, target);
						if (curTacOrder.moveParams.jump)
							moveParams |= MOVEPARAM_JUMP;
						requestMovePath(curTacOrder.selectionIndex, moveParams | MOVEPARAM_INIT | MOVEPARAM_FACE_TARGET, 14);
					}
				}
			}
		}
	}

	return(true);
}
