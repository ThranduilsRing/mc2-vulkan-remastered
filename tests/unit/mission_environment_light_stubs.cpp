// Link stubs for the shared per-frame scene light publisher in MissionEnvironmentAdapter.cpp (editor-parity-1 moved
// publishFrameLightState there). test_mission_environment.cpp never calls it; the stubs only satisfy the linker.
#include "../../mclib/camera.h"
#include "../../RenderCore/MissionEnvironment.h"
#include "../../GameOS/include/gameos.hpp"

void gos_SetNightState(bool, float) {}
void gos_SetTerrainDaylightLevel(float) {}
void gos_SetPropLightContract(const float*, const float*, float, const float*) {}
void gos_SetTerrainCameraPos(float, float, float) {}
void gos_SetTerrainMissionFlatLight(float, float, float) {}
RenderCore::LegacyMissionLighting Camera::missionLightingInputs() { return {}; }
void Camera::getPropLightContract(int[3], int[3], int&, float[3]) {}
bool g_terrainBiomeActive = false;   // mclib/terrain_init.cpp (the ColourGrade log line reads it)
