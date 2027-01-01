// TERRAIN-CLUTTER (research, MC2_TERRAIN_STONES=1): read the loaded mission for the loose pieces. Included where a
// mission finishes loading (mission_init_load.cpp, saveload_load.cpp), after objects and objectives. Reads; writes nothing of the game.
#pragma once
#include "terrain_clutter_world.h"
#include "../Gates/own/MC2_TERRAIN_STONES.h"

#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mc2::stones { void startRead(); }   // vulkan_terrain_island_run.cpp: reads the stone packs on a worker

namespace mc2::clutter {

// The outline of what is drawn: vertices of the model up to 3 m over its foot, turned and placed as the renderer does
// (render space x y z = -x z y of the world; yaw about the up axis), then their convex hull.
inline std::vector<float> drawnOutline(const TG_TypeMultiShape* shape, const glm::vec3& pos, float degrees) {
    std::vector<glm::vec2> pts;
    if (!shape) return {};
    auto* multi = const_cast<TG_TypeMultiShape*>(shape);
    const float c = std::cos(degrees * 0.017453293f), s = std::sin(degrees * 0.017453293f);
    for (float limit : {15.0f, 1e9f}) {
        for (long n = 0; n < multi->GetNumShapes(); ++n) {
            TG_TypeNode* node = multi->GetTypeNode(n);
            if (!node || node->GetNodeType() != SHAPE_NODE || S_strnicmp(node->getNodeId(), "SpotLight_", 10) == 0) continue;
            const TG_TypeVertex* v = static_cast<TG_TypeShape*>(node)->GetTypeVertices();
            const glm::vec3 centre = node->GetNodeCenter();
            for (int i = 0; v && i < node->GetNumTypeVertices(); ++i) {
                const glm::vec3 p = centre + v[i].position;
                if (p.y < limit) pts.push_back({pos.x - (p.x * c + p.z * s), pos.y - p.x * s + p.z * c});
            }
        }
        if (pts.size() >= 3) break;
    }
    if (pts.size() < 3) return {};
    std::sort(pts.begin(), pts.end(), [](const glm::vec2& a, const glm::vec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<glm::vec2> hull(2 * pts.size());
    const auto turn = [](const glm::vec2& o, const glm::vec2& a, const glm::vec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        while (k >= 2 && turn(hull[k - 2], hull[k - 1], pts[i]) <= 0) --k;
        hull[k++] = pts[i];
    }
    for (size_t i = pts.size() - 1, low = k + 1; i > 0; --i) {
        while (k >= low && turn(hull[k - 2], hull[k - 1], pts[i - 1]) <= 0) --k;
        hull[k++] = pts[i - 1];
    }
    hull.resize(k ? k - 1 : 0);
    std::vector<glm::vec2> slim;   // corners closer than 2 units say nothing
    for (const glm::vec2& p : hull)
        if (slim.empty() || glm::distance(slim.back(), p) > 2.0f) slim.push_back(p);
    std::vector<float> out;
    if (slim.size() >= 3)
        for (const glm::vec2& p : slim) { out.push_back(p.x); out.push_back(p.y); }
    return out;
}

inline void collectMission() {
    g_world.sites.clear(); g_world.cells.clear(); g_world.side = 0; ++g_world.version;
    if (!mc2::gate::get<"MC2_TERRAIN_STONES">() || !GameMap || !land || !ObjectManager) return;
    mc2::stones::startRead();
    const int side = static_cast<int>(GameMap->getWidth());
    glm::vec3 first;
    land->cellToWorld(0, 0, first);
    g_world.side = side;
    g_world.cell = Terrain::worldUnitsPerCell;
    g_world.left = first.x - g_world.cell * 0.5f;
    g_world.top = first.y + g_world.cell * 0.5f;
    g_world.cells.assign(size_t(side) * size_t(side), 0);
    for (int r = 0; r < side; ++r)
        for (int c = 0; c < side; ++c) {
            glm::vec3 p;
            land->cellToWorld(r, c, p);
            const int type = land->getTerrainType(p);
            const bool paved = type == BASE_CEMENT_TYPE || (type >= START_CEMENT_TYPE && type <= END_CEMENT_TYPE);
            int tr = 0, tc = 0;
            land->worldToTile(p, tr, tc);
            Overlays overlay = INVALID_OVERLAY;
            DWORD offset = 0;
            if (tr >= 0 && tc >= 0 && tr < Terrain::realVerticesMapSide && tc < Terrain::realVerticesMapSide) land->getOverlay(tr, tc, overlay, offset);
            const bool asphalt = overlay == PAVED_ROAD || overlay == DIRT_ROAD_TO_PAVED_ROAD || overlay == PAVED_ROAD_CROSSING_DIRT_ROAD ||
                                 overlay == DAMAGED_ROAD || overlay == RUNWAY || overlay == X_DIRT_PAVED || overlay == X_2LANEDIRT_PAVED || overlay == X_DAMAGED_PAVED;
            g_world.cells[size_t(r) * size_t(side) + size_t(c)] =
                uint8_t((GameMap->getPassable(r, c) ? kWalkable : 0) | (paved ? kPaved : 0) | (asphalt ? kAsphalt : 0) | (overlay == RUNWAY ? kRunway : 0));
        }
    const auto keepClear = [&](const glm::vec3& p, float radius) {
        for (int r = 0; r < side; ++r)
            for (int c = 0; c < side; ++c) {
                const float x = g_world.left + (float(c) + 0.5f) * g_world.cell, y = g_world.top - (float(r) + 0.5f) * g_world.cell;
                if (std::fabs(x - p.x) < radius && std::fabs(y - p.y) < radius) g_world.cells[size_t(r) * size_t(side) + size_t(c)] |= kKeepClear;
            }
    };
    for (long i = 0; i < ObjectManager->numGates; ++i)
        if (auto* gatePiece = ObjectManager->getGate(i)) keepClear(gatePiece->getPosition(), 80.0f);
    std::vector<glm::vec3> targets;
    if (Team::home)
        for (CObjective* objective : Team::home->objectives)
            for (auto* condition : objective->m_conditionList) {
                const glm::vec3 p = condition->GetObjectivePosition();
                if (p.x > -900000.0f) { targets.push_back(p); keepClear(p, 70.0f); }
            }
    const auto add = [&](GameObjectPtr obj, bool tree) {
        if (!obj || !obj->getAppearance() || !obj->getObjectType()) return;
        const AppearanceType* shape = obj->getAppearance()->getAppearanceType();
        if (!shape) return;
        const glm::vec3 p = obj->getPosition();
        // Model box: x across, y up, z along.
        const float hx = 0.5f * std::fabs(shape->typeLowerRight.x - shape->typeUpperLeft.x);
        const float hy = 0.5f * std::fabs(shape->typeLowerRight.z - shape->typeUpperLeft.z);
        const float yaw = obj->getRotation() * 0.017453293f;
        if (tree) { g_world.sites.push_back({0, p.x, p.y, std::max(std::max(hx, hy), 12.0f), 0.0f, 0.0f, 0, {}}); return; }
        const char* name = obj->getObjectType()->getAppearanceTypeName();
        if (!name || _strnicmp(name, "wire", 4) == 0) return;
        const auto has = [&](const char* part) {
            for (const char* at = name; *at; ++at)
                if (_strnicmp(at, part, std::strlen(part)) == 0) return true;
            return false;
        };
        const bool destroyed = obj->getDamage() > 0.0f;
        const auto* building = dynamic_cast<const BldgAppearanceType*>(shape);
        std::vector<float> hull;
        bool rubble = false;
        if (building) {
            auto* type = const_cast<BldgAppearanceType*>(building);
            rubble = destroyed && type->getBldgDmgRenderShape();
            hull = drawnOutline(rubble ? type->getBldgDmgRenderShape() : type->getBldgRenderShape(0), p, obj->getRotation());
        }
        float radius = std::max(hx, hy);
        for (size_t i = 0; i + 1 < hull.size(); i += 2) radius = std::max(radius, std::hypot(hull[i] - p.x, hull[i + 1] - p.y));
        const bool mine = obj->getObjectClass() != TERRAINOBJECT &&
                          (obj->getTeamId() == 0 || obj->getTeamId() == 1 || obj->getFlag(OBJECT_FLAG_CONTROLBUILDING) || obj->getFlag(OBJECT_FLAG_CAPTURABLE));
        bool objective = false;
        for (const glm::vec3& t : targets)
            if (std::fabs(t.x - p.x) < 60.0f && std::fabs(t.y - p.y) < 60.0f) objective = true;
        if (mine || objective) keepClear(p, radius + 12.0f);
        const bool junk = has("junk") || has("mechdebris") || has("crates");
        const bool vehicle = has("mechpiece") || has("lifeboat") || has("crash") || has("jet") || has("slayer") || has("shilone") || has("jeep") || has("motorcycle") ||
                             has("truck") || has("carprop") || has("transport") || has("heli") || has("plane") || has("fighter") || has("dropship");
        const bool abandoned = has("abandon");
        int kind = 5;
        if (has("rock") || has("boulder")) kind = 4;
        else if (!mine && !objective) kind = junk ? 3 : (vehicle && (destroyed || has("crash") || has("lifeboat") || has("mechpiece"))) ? 2 : (destroyed || abandoned) ? 1 : 5;
        g_world.sites.push_back({kind, p.x, p.y, std::clamp(hx, 4.0f, 120.0f), std::clamp(hy, 4.0f, 120.0f), yaw, rubble ? 1 : 0, std::move(hull)});
    };
    for (long i = 0; i < ObjectManager->numTerrainObjects; ++i) {
        auto* obj = ObjectManager->getTerrainObject(i);
        add(obj, obj && obj->getSubType() == TERROBJ_TREE);
    }
    for (long i = 0; i < ObjectManager->numBuildings; ++i) add(ObjectManager->getBuilding(i), false);
    if (const char* path = std::getenv("MC2_CLUTTER_DUMP")) g_world.save(path);
    fprintf(stderr, "[STONES] mission sites=%zu cells=%d\n", g_world.sites.size(), side);
}
}  // namespace mc2::clutter
