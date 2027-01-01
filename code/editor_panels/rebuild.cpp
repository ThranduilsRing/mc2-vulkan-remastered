#include "../game_editor_internal.h"
#include "../mechcmd2_internal.h"
#include "../../GameOS/gameos/diagnostic_trace.h"
#include "imgui.h"
#include "objmgr.h"
#include "bldng.h"
#include "gate.h"
#include "turret.h"
#include "terrobj.h"
#include "move.h"
#include "move_grid.h"
#include "terrain.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern long tempNumSpecialAreas;   // move.cpp: the footprint count the loaded mission carries

namespace game_editor::detail {
namespace {
constexpr float cliffTerrainAngle = 45.0f;   // EditorData_save.cpp:8 CliffTerrainAngle

struct RebuildCounts {
    long cells = 0, side = 0;
    long diffPassable = 0, diffForest = 0, diffLos = 0, diffRoad = 0, diffGate = 0, diffTerrain = 0, diffOverlay = 0;
    long specialsNew = 0, specialsLoaded = 0;
    bool ran = false;
    std::string why;
    std::string line;
};
RebuildCounts lastCounts;

// One object the marking pass visits: the appearance plus the kind the old editor gave it.
struct Marked { GameObject* object; int kind; };

// EditorData_save.cpp:140-224: the cell rows from the ground, in the old order of tests.
std::vector<MissionMapCellInfo> buildMoveCells(long& side, RebuildCounts& counts) {
    std::vector<MissionMapCellInfo> cells;
    side = 0;
    const int vertexSide = static_cast<int>(Terrain::realVerticesMapSide);
    const int moveSide = static_cast<int>(mc2::movegrid::moveSideForVertexSide(vertexSide));   // :79
    if (!land || !land->mapData || moveSide == 0 || moveSide > MAX_MAP_CELL_WIDTH) {
        counts.why = "terrain side not representable";
        return cells;
    }
    const int cellSide = moveSide / MAPCELL_DIM;   // :80
    cells.assign(static_cast<size_t>(moveSide) * moveSide, MissionMapCellInfo{});
    MissionMapCellInfo* pTmp = cells.data();
    const float elvAngleFactor = Terrain::worldUnitsPerVertex * std::sin(cliffTerrainAngle * DEGREES_TO_RADS);
    for (int i = 0; i < cellSide; ++i)                       // :128
        for (int cellI = 0; cellI < 3; ++cellI)
            for (int j = 0; j < cellSide; ++j)
                for (int cellJ = 0; cellJ < 3; ++cellJ) {
                    pTmp->terrain = MC_NONE_TYPE;            // :136-142
                    pTmp->overlay = static_cast<unsigned char>(INVALID_OVERLAY);
                    pTmp->road = false;
                    pTmp->specialID = 0;
                    pTmp->specialType = SPECIAL_NONE;
                    pTmp->lineOfSight = 0;
                    pTmp->passable = true;
                    pTmp->terrain = static_cast<unsigned char>(land->getTerrain(i, j));   // :144
                    if (i == 0 || j == 0 || i >= cellSide - 1 || j >= cellSide - 1) {     // :146
                        pTmp->passable = false;
                    } else {
                        const bool tlx = (long(land->mapData->topLeftVertex.x) & 1);      // :152
                        const bool tly = (long(land->mapData->topLeftVertex.y) & 1);
                        const long x = i - land->mapData->topLeftVertex.x;
                        const long y = j - land->mapData->topLeftVertex.y;
                        const bool yby2 = (y & 1) ^ tly;
                        const bool xby2 = (x & 1) ^ tlx;
                        long uvMode = 0;
                        if (yby2) uvMode = xby2 ? BOTTOMRIGHT : BOTTOMLEFT;               // :162-171
                        else uvMode = xby2 ? BOTTOMLEFT : BOTTOMRIGHT;
                        const float elv0 = land->getTerrainElevation(i, j);
                        const float elv1 = land->getTerrainElevation(i + 1, j);
                        const float elv2 = land->getTerrainElevation(i + 1, j + 1);
                        const float elv3 = land->getTerrainElevation(i, j + 1);
                        if (uvMode == BOTTOMRIGHT) {                                       // :173-190
                            if (std::fabs(elv0 - elv2) > elvAngleFactor || std::fabs(elv0 - elv1) > elvAngleFactor) pTmp->passable = false;
                            if (std::fabs(elv0 - elv2) > elvAngleFactor || std::fabs(elv0 - elv3) > elvAngleFactor) pTmp->passable = false;
                        } else {                                                           // :191-208
                            if (std::fabs(elv0 - elv1) > elvAngleFactor || std::fabs(elv0 - elv3) > elvAngleFactor) pTmp->passable = false;
                            if (std::fabs(elv1 - elv2) > elvAngleFactor || std::fabs(elv1 - elv3) > elvAngleFactor) pTmp->passable = false;
                        }
                    }
                    Overlays overlay;                                                      // :211-218
                    DWORD offset;
                    land->getOverlay(i, j, overlay, offset);
                    if (overlay != INVALID_OVERLAY) {
                        pTmp->overlay = static_cast<unsigned char>(overlay);
                        pTmp->road = true;
                    }
                    ++pTmp;
                }
    side = moveSide;
    counts.side = moveSide;
    counts.cells = static_cast<long>(cells.size());
    return cells;
}

// EditorData_save.cpp:231-312 against ObjectManager. Gate: the Gate pool; wall, bridge: a building of BUILDING_SUBTYPE_WALL /
// _LANDBRIDGE (bldng.cpp:314-320) or a terrain object of TERROBJ_WALL_* / TERROBJ_BRIDGE (terrobj.cpp:362-380); forest: the
// appearance says it (isForestClump) or the object is a tree (TERROBJ_TREE, objmgr_io.cpp:1753). Mines are left as loaded.
bool markObjects(std::vector<MissionMapCellInfo>& cells, long side, RebuildCounts& counts) {
    std::vector<Marked> list;
    long gates = 0, walls = 0, bridges = 0;
    const auto add = [&](GameObject* object, int kind) {
        // An object the editor deleted stays in its pool with exists=false (game_editor.cpp:370 sync()); it marks nothing and counts nothing.
        if (!object || !object->getExists() || !object->getAppearance()) return;
        gates += kind == SPECIAL_GATE; walls += kind == SPECIAL_WALL; bridges += kind == SPECIAL_LAND_BRIDGE;
        list.push_back({object, kind});
    };
    const auto plain = [](GameObject* object, bool tree) {
        return tree || object->getAppearance()->isForestClump() ? SPECIAL_FOREST : SPECIAL_NONE;
    };
    for (long i = 0; i < ObjectManager->getNumGates(); ++i) add(ObjectManager->getGate(i), SPECIAL_GATE);
    for (long i = 0; i < ObjectManager->getNumBuildings(); ++i) {
        BuildingPtr b = ObjectManager->getBuilding(i);
        if (!b) continue;
        const long sub = b->getSubType();
        add(b, sub == BUILDING_SUBTYPE_WALL ? SPECIAL_WALL : sub == BUILDING_SUBTYPE_LANDBRIDGE ? SPECIAL_LAND_BRIDGE
            : b->getAppearance() ? plain(b, false) : SPECIAL_NONE);
    }
    for (long i = 0; i < ObjectManager->getNumTerrainObjects(); ++i) {
        TerrainObjectPtr t = ObjectManager->getTerrainObject(i);
        if (!t) continue;
        const long sub = t->getSubType();
        const bool wall = sub == TERROBJ_WALL_HEAVY || sub == TERROBJ_WALL_MEDIUM || sub == TERROBJ_WALL_LIGHT;
        add(t, wall ? SPECIAL_WALL : sub == TERROBJ_BRIDGE ? SPECIAL_LAND_BRIDGE : t->getAppearance() ? plain(t, sub == TERROBJ_TREE || sub == TERROBJ_FOREST) : SPECIAL_NONE);
    }
    for (long i = 0; i < ObjectManager->getNumTurrets(); ++i) add(ObjectManager->getTurret(i), SPECIAL_NONE);
    counts.specialsNew = gates + walls + bridges;
    if (counts.specialsNew > MAX_SPECIAL_AREAS) {   // :251-257
        counts.why = "Too many gates, walls and bridges for MOVE: " + std::to_string(counts.specialsNew) + " > " + std::to_string(MAX_SPECIAL_AREAS) + ".";
        return false;
    }
    const mc2::movegrid::MoveCellGrid grid{cells.data(), side};
    long gateCount = 0, wallCount = 0, bridgeCount = 0;
    for (const auto& m : list) {
        int counter = 0;
        if (m.kind == SPECIAL_GATE) counter = static_cast<int>(gateCount++);                          // :274
        else if (m.kind == SPECIAL_WALL) counter = static_cast<int>(gates + wallCount++);             // :284
        else if (m.kind == SPECIAL_LAND_BRIDGE) counter = static_cast<int>(gates + walls + bridgeCount++);   // :294
        m.object->getAppearance()->markTerrain(grid, m.kind, counter);
    }
    return true;
}

// Every diff row printed is one of the 20 worst; "worst" here is the first 20 in row-major order.
void compareCells(const std::vector<MissionMapCellInfo>& cells, long side, RebuildCounts& counts) {
    const bool rows = mc2_diag::tagRequested("MOVE_REBUILD");
    std::array<long, 7> printed{};
    const auto note = [&](int field, const char* name, long& count, long r, long c, long fresh, long loaded) {
        ++count;
        if (rows && printed[field]++ < 20)
            std::fprintf(stderr, "[MOVE_REBUILD v2] row field=%s r=%ld c=%ld new=%ld loaded=%ld\n", name, r, c, fresh, loaded);
    };
    for (long r = 0; r < side; ++r)
        for (long c = 0; c < side; ++c) {
            const auto& n = cells[static_cast<size_t>(r * side + c)];
            if (static_cast<long>(GameMap->getPassable(r, c)) != static_cast<long>(n.passable)) note(0, "passable", counts.diffPassable, r, c, n.passable, GameMap->getPassable(r, c));
            if (static_cast<long>(GameMap->getForest(r, c)) != static_cast<long>(n.forest)) note(1, "forest", counts.diffForest, r, c, n.forest, GameMap->getForest(r, c));
            const long los = n.lineOfSight & 0xF;
            const long loadedLos = static_cast<long>(GameMap->map[static_cast<size_t>(r * GameMap->width + c)].getLocalHeight());
            if (los != loadedLos) note(2, "los", counts.diffLos, r, c, los, loadedLos);
            if (static_cast<long>(GameMap->getRoad(r, c)) != static_cast<long>(n.road)) note(3, "road", counts.diffRoad, r, c, n.road, GameMap->getRoad(r, c));
            if (static_cast<long>(GameMap->getGate(r, c)) != static_cast<long>(n.gate)) note(4, "gate", counts.diffGate, r, c, n.gate, GameMap->getGate(r, c));
            if (static_cast<long>(GameMap->getTerrain(r, c)) != (n.terrain & 0xF)) note(5, "terrain", counts.diffTerrain, r, c, n.terrain & 0xF, GameMap->getTerrain(r, c));
            if (static_cast<long>(GameMap->getOverlay(r, c)) != (n.overlay & 0x3)) note(6, "overlay", counts.diffOverlay, r, c, n.overlay & 0x3, GameMap->getOverlay(r, c));
        }
}

// Builds the cells again from the running scene and compares them with the loaded GameMap. Nothing is written back.
void compareMovement() {
    lastCounts = {};
    auto& counts = lastCounts;
    counts.ran = true;
    if (!GameMap || !ObjectManager || !land) { counts.why = "no mission loaded"; return; }
    long side = 0;
    auto cells = buildMoveCells(side, counts);
    if (cells.empty()) return;
    if (GameMap->width != side || GameMap->height != side) {
        counts.why = "loaded map is " + std::to_string(GameMap->width) + " x " + std::to_string(GameMap->height) + ", rebuilt is " + std::to_string(side);
        return;
    }
    if (!markObjects(cells, side, counts)) return;
    counts.specialsLoaded = tempNumSpecialAreas;
    compareCells(cells, side, counts);
    char text[384];
    std::snprintf(text, sizeof text,
        "[MOVE_REBUILD v2] map=%s cells=%ld diff_passable=%ld diff_forest=%ld diff_los=%ld diff_road=%ld diff_gate=%ld diff_terrain=%ld diff_overlay=%ld specials=%ld/%ld",
        missionName, counts.cells, counts.diffPassable, counts.diffForest, counts.diffLos, counts.diffRoad, counts.diffGate,
        counts.diffTerrain, counts.diffOverlay, counts.specialsNew, counts.specialsLoaded);
    counts.line = text;
    std::fprintf(stderr, "%s\n", text);
}

void drawRebuild() {
    ImGui::TextWrapped("Builds the movement cells again from this map and compares them with the loaded ones. Nothing is saved.");
    if (ImGui::Button("Compare movement data with this map")) compareMovement();
    if (!lastCounts.ran) return;
    if (lastCounts.line.empty()) { ImGui::TextWrapped("Not compared: %s", lastCounts.why.c_str()); return; }
    ImGui::TextWrapped("%s", lastCounts.line.c_str());
}

const bool registered = (registerPanel(Panel{"Map data", nullptr, drawRebuild, nullptr, nullptr, nullptr}), true);
}
}
