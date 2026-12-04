#pragma once
#include <cstdint>

namespace mc2::platform {
bool QueryVideoPcmFormat(int* rate, int* channels);
bool BeginVideoPcm(int rate, int channels);
void PushVideoPcm(const std::int16_t* samples, int frameCount);
void PauseVideoPcm(bool paused);
void EndVideoPcm();
int VideoPcmFramesConsumed();
bool IsVideoPcmActive();
}
