// GameAdapters/SkyWeatherModule.h
//
// The sky + weather engine module (LIGHTING-04.2), the same shape as the vegetation module:
// one interface the game calls, one player switch (the "Sky and weather" graphics option, ships ON).
// It owns the additions over the classic frame: the atmosphere (aerial perspective), the volumetric cloud
// shadows and the authored mission weather. Off = exactly the classic frame (HDRI sky, legacy cloud
// shadows, legacy rain); the mission lighting (sun, ambient, IBL) is untouched either way.
//
// Include discipline: pure interface, zero #include directives (see SkyRenderAdapter.h).

#pragma once

namespace GameAdapters {
namespace SkyWeather {

// The player switch (option SkyWeather). Read every call; flipping it applies on the next frame.
bool isEnabled();

// Called once per mission after mission->theSkyNumber is known. Selects the mission sky asset.
// The lighting-side sky (IBL, water reflections) is selected whether the module is on or off.
void missionLoaded(int skyNumber);

// Draws the visible sky (HDRI today), on or off. No-op when the sky asset is not ready.
// viewMat, projMat: column-major float[16]; see Sky::renderHdri.
void renderSky(const float* viewMat, const float* projMat);

// True when the authored mission precipitation may be drawn this frame (module on); the legacy rain is not gated.
bool precipitationActive();

}  // namespace SkyWeather
}  // namespace GameAdapters
