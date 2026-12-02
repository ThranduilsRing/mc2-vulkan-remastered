#pragma once
#include "../GameOS/gameos/visual_tuning_profile.h"
#include "../RenderCore/MissionWeather.h"
#include <optional>

class Camera;
class FitIniFile;

namespace GameAdapters::Environment {
VisualTuningSource readProfileSource(std::string_view path);
std::optional<RenderCore::MissionWeather> readMissionWeather(std::string_view mission);
unsigned long readSavedWeatherTick(FitIniFile& file);
void writeSavedWeatherTick(FitIniFile& file, unsigned long tick);
void publishWeather(const RenderCore::WeatherSample& sample, unsigned long tick);
void queuePrecipitation(Camera& camera, const RenderCore::WeatherSample& sample, unsigned long tick);
const RenderCore::LegacyMissionLighting& publishLighting(const RenderCore::LegacyMissionLighting& lighting);
// The per-frame scene light state of a mission camera, the one producer the game and the editor share: camera position,
// the resolved mission lighting (environment), flat light, night state, daylight level and the prop light contract.
void publishFrameLightState(Camera& cam);
}
