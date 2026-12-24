// perf_readout.h -- the optional FPS / frame-time text in the corner of the screen (Options > Performance > Performance readout).
//
// WHAT: 0.5 s rolling averages of the frame interval (FPS), the CPU part of it and the GPU frame span, and the text line built from them.
// Mode Off (default) draws nothing and costs one branch per frame; FPS shows the rate; FPS + ms adds CPU ms and GPU ms.
// WHY header-only: the unit test pins the averaging and the text with no engine link. The numbers come from the main loop (gameosmain.cpp:
// the frame interval `dt`, minus the present/cap wait when the hitch trace splits it, and the GPU frame span of vk_gpu_profile when
// MC2_VK_GPU_TIMESTAMPS armed it; otherwise the GPU field says "--"). The text is drawn by GuiRuntime::Render (ImGui foreground list)
// and never while a visual-diff or smoke capture runs.
#pragma once
#include <cstdio>
#include <string>

namespace mc2::perfreadout {

inline constexpr int Off = 0, Fps = 1, FpsMs = 2;   // modes

inline constexpr double kWindowSeconds = 0.5;

struct Averager {
    double sumFrameMs = 0, sumCpuMs = 0, sumGpuMs = 0;
    int frames = 0, gpuFrames = 0;
    double elapsedMs = 0;
    // The last completed window.
    bool hasSample = false;
    bool cpuIsWholeFrame = false;
    double fps = 0, cpuMs = 0, gpuMs = -1;   // gpuMs < 0: no GPU span in the window

    // frameMs: the frame interval; cpuMs: the part of it that was CPU work (or the whole frame when cpuWholeFrame); gpuMs < 0 when unknown. True when a window completed.
    bool add(double frameMs, double cpu, double gpu, bool cpuWholeFrame = false) {
        if (!(frameMs > 0.0)) return false;
        sumFrameMs += frameMs; sumCpuMs += cpu; ++frames; elapsedMs += frameMs;
        if (gpu >= 0.0) { sumGpuMs += gpu; ++gpuFrames; }
        if (elapsedMs < kWindowSeconds * 1000.0) return false;
        fps = 1000.0 * frames / sumFrameMs;
        cpuMs = sumCpuMs / frames;
        cpuIsWholeFrame = cpuWholeFrame;
        gpuMs = gpuFrames > 0 ? sumGpuMs / gpuFrames : -1.0;
        hasSample = true;
        sumFrameMs = sumCpuMs = sumGpuMs = elapsedMs = 0; frames = gpuFrames = 0;
        return true;
    }
};

// "144 FPS" / "144 FPS  6.9 ms CPU  3.1 ms GPU" ("ms frame" instead of "ms CPU" when the second value is the whole frame interval; "--" when the GPU span is unknown); empty when Off or before the first window.
inline std::string formatLine(int mode, const Averager& a) {
    if (mode == Off || !a.hasSample) return {};
    char buf[96];
    if (mode == Fps) { std::snprintf(buf, sizeof(buf), "%.0f FPS", a.fps); return buf; }
    const char* cpuLabel = a.cpuIsWholeFrame ? "frame" : "CPU";
    if (a.gpuMs >= 0.0) std::snprintf(buf, sizeof(buf), "%.0f FPS  %.1f ms %s  %.1f ms GPU", a.fps, a.cpuMs, cpuLabel, a.gpuMs);
    else std::snprintf(buf, sizeof(buf), "%.0f FPS  %.1f ms %s  -- ms GPU", a.fps, a.cpuMs, cpuLabel);
    return buf;
}

// Engine state: one averager, the mode set by the option, the current text.
inline Averager g_avg;
inline int g_mode = Off;
inline std::string g_text;

inline void setMode(int mode) {
    const int m = mode < Off ? Off : mode > FpsMs ? FpsMs : mode;
    if (m == g_mode) return;
    g_mode = m;
    g_avg = Averager{};
    g_text.clear();
}
inline int mode() { return g_mode; }
// Main loop, once per frame. Returns at once while Off.
inline void frameTick(double frameMs, double cpuMs, double gpuMs, bool cpuWholeFrame = false) {
    if (g_mode == Off) return;
    if (g_avg.add(frameMs, cpuMs, gpuMs, cpuWholeFrame)) g_text = formatLine(g_mode, g_avg);
}
inline const char* text() { return g_mode == Off ? "" : g_text.c_str(); }

}  // namespace mc2::perfreadout
