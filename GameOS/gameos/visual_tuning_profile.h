#pragma once
#include "mc2_czstring.h"
#include "../../RenderCore/MissionEnvironment.h"
#include <optional>
#include <array>
#include <string_view>

// MISSION-VISUAL-TUNING-1: optional per-mission renderer tuning profiles.
//
// Reads data/visual_tuning.json at mission start and applies global defaults
// then mission-specific overrides to existing renderer globals/tunables.
//
// Precedence: engine defaults < profile defaults < mission overrides < env vars < ImGui.
// Every load resets all supported values; missing entries cannot inherit a mission.
// Invalid/unknown key = one-time warning, no crash.
//
// Override profile path with env var MC2_VISUAL_TUNING_FILE.

void visualTuning_applyProfile(mc2::czstring missionName);
bool visualTuning_saveCurrentToMission();  // write current slider state to JSON for active mission

// Tune mode (owner 11-29): live edits of profile keys, per-panel save into the same profile file, revert and reset sources.
bool visualTuning_setLive(std::string_view key, float value);        // validated; applies to the renderer this frame
void visualTuning_setSunListener(void (*fn)());                      // called after a live sun* key edit
void visualTuning_setSunBaseline(const std::array<float, 6>& values);
std::optional<float> visualTuning_value(std::string_view key);       // current resolved value
std::optional<float> visualTuning_defaultValue(std::string_view key);  // engine default (Reset)
std::optional<float> visualTuning_savedValue(std::string_view key);  // the profile files' value for this mission (Revert)
// Writes only `keys` into the active mission's entry, or the "defaults" block, of the editable profile.
bool visualTuning_saveKeys(const std::vector<std::string>& keys, bool toDefaults);

// Per-mission sun override (sunPitch/sunYaw/sunColorR/G/B): nullopt = key absent, keep the mission's sun.
std::optional<float> visualTuning_sunValue(std::string_view key);
// Optional per-mission timeOfDay{} block as JSON text; empty = none (the mission stays Fixed, bit-identical to stock).
const std::string& visualTuning_timeOfDay();
bool visualTuning_saveLighting(std::string_view mission, const std::map<std::string, float>& sun,
                               const std::optional<std::string>& timeOfDay);
// Mover (mech/prop) shadow sharpness 0..3 from "moverShadowSharpness"; see shadow_mover_fit.h.
float visualTuning_moverShadowSharpness();
const char* visualTuning_getProfilePath();
const char* visualTuning_getActiveMission();
bool        visualTuning_hasProfileFile();
int         visualTuning_getAppliedKeyCount();

struct VisualTuningSource {
    std::string path;
    std::string provider;
    std::string text;
    bool editable = false;
    std::string error;
};

// Version 1 is the unversioned shipped flat-key vocabulary. Version 2 records
// that vocabulary in an explicit compatibility environment without changing it.
RenderCore::MissionEnvironment visualTuning_resolve(
    std::string_view mission, const std::vector<VisualTuningSource>& sources,
    const std::map<std::string, float>& sessionOverrides = {});
const RenderCore::MissionEnvironment& visualTuning_environment();
void visualTuning_setMissionLighting(const RenderCore::LegacyMissionLighting& lighting);
std::string visualTuning_environmentJson();
