#pragma once
namespace mc2::sim {
struct UnitAnimState;
// Presentation still refreshes transforms while paused, but its visual clocks must stop.
constexpr float presentationAnimationSeconds(float seconds, bool frozen) {
    return frozen ? 0.0f : seconds;
}
// The linear clip clock shared by buildings, vehicles and gameplay VTOLs.
void advanceLinearAnimation(UnitAnimState& state, float rate, long frames, float seconds);
// The frame drawn between the previous tick's frame and the latest one, alpha = share of the tick elapsed. A looping clip takes the
// short way round its wrap (like sampleTime in presentImportedAnimation); a one-shot clip blends directly.
inline float blendLinearFrame(float previous, float current, long frames, bool looping, float alpha) {
    if (frames <= 0) return current;
    alpha = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
    float delta = current - previous;
    if (looping) {
        const float half = static_cast<float>(frames) * 0.5f;
        if (delta > half) delta -= static_cast<float>(frames);
        else if (delta < -half) delta += static_cast<float>(frames);
    }
    float frame = previous + delta * alpha;
    if (looping) {
        if (frame >= static_cast<float>(frames)) frame -= static_cast<float>(frames);
        else if (frame < 0.0f) frame += static_cast<float>(frames);
    }
    return frame;
}
}
