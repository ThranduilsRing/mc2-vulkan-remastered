// airfield_footprints.h -- MC2_AIRFIELD_WORN: the ground outlines of mc2_01's buildings, fences and wrecks, for the dirt
// drifts and the contact shade at their foot. Called after the objects are loaded (new mission and loaded game). Reads;
// writes nothing of the game.
#pragma once
#include "../GameOS/gameos/airfield_wear_table.h"

#include <cmath>

namespace mc2airfield {

inline void collectFootprints() {
    g_footprints.clear();
    ++g_footVersion;
    if (!g_isAirfieldMission || !mc2::options::loadWornLook() || !ObjectManager) return;   // not active(): the Rendering budget can be raised inside the mission
    const auto add = [&](GameObjectPtr obj) {
        if (!obj || !obj->getAppearance()) return;
        const AppearanceType* shape = obj->getAppearance()->getAppearanceType();
        if (!shape) return;
        const glm::vec3 p = obj->getPosition();
        if (p.x < AW_X0 || p.y < AW_Y0 || p.x > AW_X0 + AW_NX * AW_CELL || p.y > AW_Y0 + AW_NY * AW_CELL) return;
        const glm::vec3 a = shape->typeUpperLeft, b = shape->typeLowerRight;   // model box: x across, y up, z along
        if (std::fabs(b.y - a.y) < 8.0f) return;                               // flat things (pads, markers) stand on nothing
        // wrecks and vehicles just stand on the concrete: nothing under or around them (their boxes reach out to the wing tips)
        for (const char* wreck : {"shilonep", "slayerp", "privatejet", "ordnancetruckprop"})
            if (shape->name && S_stricmp(shape->name, wreck) == 0) return;
        const float c = std::cos(obj->getRotation() * 0.017453293f), s = std::sin(obj->getRotation() * 0.017453293f);
        const float corner[4][2] = {{a.x, a.z}, {b.x, a.z}, {b.x, b.z}, {a.x, b.z}};
        Footprint f;
        for (int k = 0; k < 4; ++k) {   // placed as the renderer does: render x y z = -x z y of the world
            f.p[k][0] = p.x - (corner[k][0] * c + corner[k][1] * s);
            f.p[k][1] = p.y - corner[k][0] * s + corner[k][1] * c;
        }
        g_footprints.push_back(f);
    };
    g_trees.clear();
    for (long i = 0; i < ObjectManager->numTerrainObjects; ++i) {
        auto* obj = ObjectManager->getTerrainObject(i);
        if (!obj) continue;
        if (obj->getSubType() != TERROBJ_TREE) { add(obj); continue; }
        // only what has a trunk: the "tree" kind also holds knee-high bushes and small props, which break no concrete
        const AppearanceType* shape = obj->getAppearance() ? obj->getAppearance()->getAppearanceType() : nullptr;
        if (!shape || std::fabs(shape->typeLowerRight.y - shape->typeUpperLeft.y) < 30.0f) continue;
        const glm::vec3 p = obj->getPosition();
        if (p.x > AW_X0 - 64.0f && p.y > AW_Y0 - 64.0f && p.x < AW_X0 + AW_NX * AW_CELL + 64.0f && p.y < AW_Y0 + AW_NY * AW_CELL + 64.0f)
            g_trees.push_back({p.x, p.y});
    }
    for (long i = 0; i < ObjectManager->numBuildings; ++i) add(ObjectManager->getBuilding(i));
    fprintf(stderr, "[AIRFIELD] footprints=%zu trees=%zu\n", g_footprints.size(), g_trees.size());
}
}  // namespace mc2airfield
