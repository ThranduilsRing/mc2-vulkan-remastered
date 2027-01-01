#include "combat_sim_hash.h"
#include "objmgr_internal.h"
#include "save_archive.h"
#include "mech_value_codec.h"
#include "unit_owner.h"

static_assert(mc2::owner::commanderCount == MAX_COMMANDERS);

std::uint64_t combatSimulationHash(GameObjectManager& manager)
{
    mc2::save::Archive state;
    // Owners (co-op): a PC that disagrees about the seats, or about who commands one mover, differs at this step and not minutes later.
    mc2::owner::seatFields(state, mc2::owner::matchSeats());
    for (std::int32_t c = 0; c < MAX_COMMANDERS; ++c) {
        auto* commander = Commander::commanders[c];
        if (!commander) continue;
        for (std::int32_t g = 0; g < MAX_MOVERGROUPS; ++g) {
            auto* group = commander->getGroup(g);
            if (!group || group->getNumMovers() <= 0) continue;
            std::vector<std::int32_t> members;
            for (long m = 0; m < group->getNumMovers(); ++m) {
                auto* mover = dynamic_cast<Mover*>(manager.getByWatchID(group->moverWIDs[m]));   // getMover is fatal on a stale id
                members.push_back(mover ? static_cast<std::int32_t>(mover->getPartId()) : 0);
            }
            auto* point = dynamic_cast<Mover*>(manager.getByWatchID(group->pointWID));
            mc2::owner::groupFields(state, c, g, point ? static_cast<std::int32_t>(point->getPartId()) : 0, members);
        }
    }
    for (std::int32_t i = 1; i <= manager.getMaxObjects(); ++i) {
        auto* object = manager.get(i);
        if (!object || !object->getExists()) continue;
        std::int32_t id = object->getPartId();
        auto kind = static_cast<std::uint32_t>(object->getObjectClass());
        auto status = object->getStatus();
        auto position = object->getPosition();
        auto rotation = object->getRotation();
        auto damage = object->getDamage();
        auto tangible = object->getTangible();
        auto falling = object->getFlag(OBJECT_FLAG_FALLING);
        state(i, id, kind, status, position.x, position.y, position.z, rotation, damage, tangible, falling);
        if (auto* mover = dynamic_cast<Mover*>(object)) {
            combatMoverFields(state, *mover);
            mc2::owner::ownerFields(state, static_cast<std::int32_t>(mover->getCommanderId()), static_cast<std::int32_t>(mover->getTeamId()),
                static_cast<std::int32_t>(mover->getGroupId()), mover->isOnGUI(), mover->getAwake());
        }
        if (auto* mech = dynamic_cast<BattleMech*>(object)) {
            mc2::save::heatFields(state, mech->heatState);
            state(mech->heatState.capacity, mech->chassisHeatPoints, mech->heatSinkAdjustmentPoints);
        }
        if (auto* bolt = dynamic_cast<WeaponBolt*>(object)) {
            auto hash = bolt->simulationHash(); state(i, hash);
        } else if (auto* explosion = dynamic_cast<Carnage*>(object)) {
            auto carnageKind = static_cast<std::uint32_t>(explosion->carnageType);
            state(i, carnageKind, explosion->ownerWID,
                  explosion->info.explosion.timer, explosion->info.explosion.radius,
                  explosion->info.explosion.chunkSize, tangible, explosion->hitAttackerWID);
        } else if (auto* artillery = dynamic_cast<Artillery*>(object)) {
            auto boom = artillery->getFlag(OBJECT_FLAG_BOOM);
            state(i, artillery->artilleryType, artillery->teamId, artillery->commanderId,
                  artillery->info.strike.timeToImpact, artillery->info.strike.timeToLaunch,
                  artillery->info.strike.timeToBlind, artillery->info.strike.sensorRange, boom);
        }
    }
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : state.bytes()) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}
