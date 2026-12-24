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

// The pose of a save: tilt, rotation and the altitude Camera::init rebuilt from NewScale.
struct LoadedCameraPose {
	float pitch;
	float rotation;
	float altitude;
};

// activate() ends in allNormal(), which puts tilt, zoom and rotation back to the preset. The load calls this right after it:
// the pose comes back, the altitude goal is the same altitude (else the next update eases it back to the preset) and the
// tilt is applied without easing. Cam needs setRotation(glm::vec3-like), setCameraAltitudeDesired, tiltValue.
template <class Cam, class Vec3>
void restoreLoadedCameraPose(Cam& cam, const LoadedCameraPose& v)
{
	Vec3 rot;
	rot.x = v.pitch;
	rot.y = v.rotation;
	rot.z = v.altitude;
	cam.setRotation(rot);
	cam.setCameraAltitudeDesired(v.altitude);
	cam.tiltValue(v.pitch);
}

} // namespace mc2cam
