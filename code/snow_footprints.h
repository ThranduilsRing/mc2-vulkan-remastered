// snow_footprints.h -- outlines of the mission's buildings, wrecks and parked things, for where snow melts off the paving.
// Included where a mission finishes loading (mission_init_load.cpp, saveload_load.cpp). Reads; writes nothing of the game.
#pragma once
#include "../GameOS/gameos/snow_slab_objects.h"

#include <cmath>

namespace mc2snow {

inline void collectObjects() {
    mc2terrain::g_slabObjects.clear();
    ++mc2terrain::g_slabObjectVersion;
    if (!ObjectManager) return;
    const auto add = [&](GameObjectPtr obj) {
        if (!obj || !obj->getAppearance()) return;
        const AppearanceType* shape = obj->getAppearance()->getAppearanceType();
        if (!shape) return;
        const glm::vec3 p = obj->getPosition();
        const glm::vec3 a = shape->typeUpperLeft, b = shape->typeLowerRight;   // model box: x across, y up, z along
        if (std::fabs(b.y - a.y) < 8.0f) return;                               // flat things (pads, markers)
        const float c = std::cos(obj->getRotation() * 0.017453293f), s = std::sin(obj->getRotation() * 0.017453293f);
        const float corner[4][2] = {{a.x, a.z}, {b.x, a.z}, {b.x, b.z}, {a.x, b.z}};
        mc2terrain::SlabObject o;
        for (int k = 0; k < 4; ++k) {   // placed as the renderer does: render x y z = -x z y of the world
            o.p[k][0] = p.x - (corner[k][0] * c + corner[k][1] * s);
            o.p[k][1] = p.y - corner[k][0] * s + corner[k][1] * c;
        }
        o.height = std::fabs(b.y - a.y);
        mc2terrain::g_slabObjects.push_back(o);
    };
    for (long i = 0; i < ObjectManager->numTerrainObjects; ++i) {
        auto* obj = ObjectManager->getTerrainObject(i);
        if (obj && obj->getSubType() != TERROBJ_TREE) add(obj);
    }
    for (long i = 0; i < ObjectManager->numBuildings; ++i) add(ObjectManager->getBuilding(i));
}
}  // namespace mc2snow
