// Gameplay-camera smoothing time constant: the CameraSmoothMs option, with MC2_CAMERA_SMOOTH still overriding when it is set.
//
// WHAT: the two pure functions mclib/camera.cpp uses for camSmoothTau / camSmoothAlpha. WHY: header-only so the unit test proves the default
// equals the shipped 100 ms exponential approach at any frame time and that 0 is the legacy snap (alpha 1).
#pragma once
#include <cmath>

namespace mc2::camsmooth {

// Seconds. The env var (when set) wins over the option; both are milliseconds, clamped to [0, 2000] like the env var always was.
inline float tauSeconds(bool envSet, float envMs, float optionMs) {
    const float ms = envSet ? envMs : optionMs;
    return (ms < 0.f ? 0.f : ms > 2000.f ? 2000.f : ms) * 0.001f;
}

// Exponential-approach blend factor for a step of dt seconds (frame-rate independent); tau <= 0 snaps.
inline float alpha(float tau, float dt) {
    if (tau <= 0.0f) return 1.0f;
    const float a = 1.0f - std::exp(-dt / tau);
    return a > 1.0f ? 1.0f : a;
}

}  // namespace mc2::camsmooth
