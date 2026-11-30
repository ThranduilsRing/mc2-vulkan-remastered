#pragma once
#include "../GameOS/gameos/visual_tuning_profile.h"

class Camera;

namespace GameAdapters::Environment {
VisualTuningSource readProfileSource(std::string_view path);
const RenderCore::LegacyMissionLighting& publishLighting(const RenderCore::LegacyMissionLighting& lighting);
// The per-frame scene light state of a mission camera, the one producer the game and the editor share: camera position,
// the resolved mission lighting (environment), flat light, night state, daylight level and the prop light contract.
void publishFrameLightState(Camera& cam);
}
