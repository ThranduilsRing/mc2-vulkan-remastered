#pragma once

// Full-screen front-end videos (campaign intro, cutscenes): who may skip them.

// A harness boot (MC2_BOOT_TO_BAY or MC2_BOOT_LOAD_SAVE) with MC2_MENU_CANARY_SKIP_INTRO drops the videos; a player start never does.
constexpr bool harnessSkipsVideos(bool bootToBay, bool bootLoadSave, bool skipIntro)
{
    return (bootToBay || bootLoadSave) && skipIntro;
}

// The player's skip (Esc, Space, click) counts only as a fresh press: a key or button held or queued from before the video started (the Game
// Rules ACCEPT click, or keys typed while a mod-layer mount blocked the frame loop) must not end the intro on its first frame.
struct MovieSkipGate
{
    bool armed = false;
    int framesSeen = 0;
    static constexpr int kGraceFrames = 3;

    void reset() { armed = false; framesSeen = 0; }

    // Call once per video frame with the skip keys' down state; true = stop the video now.
    bool update(bool skipKeyDown)
    {
        const bool fresh = framesSeen >= kGraceFrames;
        ++framesSeen;
        if (!skipKeyDown)
        {
            armed = true;
            return false;
        }
        return armed && fresh;
    }
};
