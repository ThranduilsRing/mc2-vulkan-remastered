#pragma once
#include <algorithm>
#include <cmath>

namespace mc2cam {
// Wheel notches are events, so use the legacy 60 Hz step independent of frame time.
inline float wheelZoomAmount(float increment, float baseFrameLength, float scale) {
    return increment * 18.0f * scale / (60.0f * baseFrameLength);
}

inline float zoomElevationTarget(float target, float bound, float amount, float scale, float momentum) {
    const float fraction = std::clamp(amount / std::max(scale, 0.01f) * 0.045f
        * (1.0f + momentum * 0.3f), 0.0f, 0.25f);
    return target + (bound - target) * fraction;
}

// Eye lift over the terrain floor for a given clearance (eye height minus floor): zero at and above
// the band, -clearance below -band, matching slopes at both edges so a zoom that sweeps the eye
// across the floor changes eye height and pitch continuously.
inline float floorLift(float clearance, float band) {
    return clearance >= band ? 0.0f
        : clearance <= -band ? -clearance
        : (band - clearance) * (band - clearance) / (4.0f * band);
}

// A scripted cinematic goal z was authored against the stock terrain; a focus below the ground it is over would aim the
// shot into the hillside, so a movie-mode focus never sinks beneath the terrain.
inline float scriptedFocusZ(float scriptedZ, float groundZ) {
    return std::max(scriptedZ, groundZ);
}

// Where the camera looks: the ground focus and the two rotation angles.
struct ViewPose { float focusX, focusY, pitch, yaw; };

// True when the two poses differ by more than a script re-applying the pose it holds (no motion, angles to a hundredth of a degree).
inline bool movesView(const ViewPose& a, const ViewPose& b) {
    return std::fabs(a.focusX - b.focusX) > 1.0f || std::fabs(a.focusY - b.focusY) > 1.0f
        || std::fabs(a.pitch - b.pitch) > 0.01f || std::fabs(std::remainder(a.yaw - b.yaw, 360.0f)) > 0.01f;
}

// Inside a movie, a scripted hard-set that moves the view is a cut, and a cut is not a zoom: the altitude ease never runs
// across it. The shot opens on the altitude it holds (the ease target) with no momentum, so its first frame already has the final
// framing (stock never eased cameraAltitude). The pose that opens the movie (set before movie mode) and a held shot (the same
// pose again) keep the altitude they were given. Returns the altitude to render.
inline float scriptedAltitude(float scripted, float desired, float& velocity, const ViewPose& set, const ViewPose& viewed, bool inMovie) {
    if (!inMovie || !movesView(set, viewed)) return scripted;
    velocity = 0.0f;
    return desired;
}

// The far-zoom scale approaches zero; a stalled frame must not fling the camera.
inline float panStep(float increment, float scale, float dt, float baseFrameLength) {
    return increment / std::max(scale, 0.1f) * std::clamp(dt, 0.0f, 0.05f) / baseFrameLength;
}

// Exact critically damped spring for a constant target over dt (seconds).
inline float easeElevation(float value, float target, float& velocity, float dt, float lo, float hi) {
    target = std::clamp(target, lo, hi);
    value = std::clamp(value, lo, hi);
    if (!(dt > 0.0f)) return value;
    constexpr float omega = 20.0f;
    const float offset = value - target;
    const float c = velocity + omega * offset;
    const float decay = std::exp(-omega * dt);
    const float next = target + (offset + c * dt) * decay;
    velocity = (velocity - omega * c * dt) * decay;
    if ((offset < 0 && next > target) || (offset > 0 && next < target) || next < lo || next > hi) {
        velocity = 0;
        return std::clamp(next, std::min(value, target), std::max(value, target));
    }
    return next;
}
}
