// CameraClipHistory.h - the previous-frame world-to-clip matrix for motion vectors (docs/plans/2026-11-06-temporal-aa.md).
// Keyed on the RENDER-frame clock (g_mc2RenderFrame, once per presented frame). The sim frame counter
// (g_mc2FrameCounter) also advances once per extra sim tick, so a render frame that ran 2+ ticks (below
// 30 fps, sim speed > 1x, a hitch) looked like a gap: previous = current, zero camera motion while the camera
// zoomed or orbited, and the temporal upscaler smeared the terrain that frame (870 r12, owner 12-21 15:35).
#pragma once
#include <cstdint>
#include <cstring>

namespace RenderCore {

class CameraClipHistory {
public:
    // Called one or more times per render frame; returns the last matrix of render frame N-1.
    // First call or any gap in the render clock (load, skipped frame) is a history reset: previous = current.
    const float* update(uint32_t renderFrame, const float clip[16]) {
        if (!have_ || (renderFrame != lastFrame_ && renderFrame != lastFrame_ + 1u))
            std::memcpy(prev_, clip, sizeof(prev_));
        else if (renderFrame == lastFrame_ + 1u)
            std::memcpy(prev_, last_, sizeof(prev_));
        std::memcpy(last_, clip, sizeof(last_));
        lastFrame_ = renderFrame;
        have_ = true;
        return prev_;
    }

private:
    float last_[16]{}, prev_[16]{};
    uint32_t lastFrame_ = 0;
    bool have_ = false;
};

}  // namespace RenderCore
