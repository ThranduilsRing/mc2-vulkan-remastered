// GameAdapters/SkyWeatherModule.cpp -- see SkyWeatherModule.h.

#include "SkyWeatherModule.h"
#include "SkyRenderAdapter.h"
#include "Gates/render_options.h"

namespace GameAdapters {
namespace SkyWeather {

bool isEnabled() { return mc2::options::current().skyWeather; }

void missionLoaded(int skyNumber) { Sky::setSkyNumber(skyNumber); }

void renderSky(const float* viewMat, const float* projMat)
{
    if (!Sky::isHdriReady()) return;   // else: the black sky baseline
    Sky::renderHdri(viewMat, projMat);   // the HDRI is the sky on or off; the switch only adds the atmosphere on top
}

bool precipitationActive() { return isEnabled(); }

}  // namespace SkyWeather
}  // namespace GameAdapters
