// A save holds the camera zoom as NewScale only. Camera::init rebuilds the altitude that produced it, so a resumed camera
// re-saves the same bytes and the load keeps the zoom the player had.
#pragma once

namespace mc2cam {

// NewScale = 1 - (altitude - altitudeMin) / testMax, solved for the altitude.
inline float altitudeFromNewScale(float newScale, float altitudeMin, float testMax)
{
	return altitudeMin + (1.0f - newScale) * testMax;
}

inline float newScaleFromAltitude(float altitude, float altitudeMin, float testMax)
{
	return 1.0f - ((altitude - altitudeMin) / testMax);
}

} // namespace mc2cam
