#pragma once
// Pure state machine for "mute audio while the window is unfocused". The engine feeds it the
// wanted state once per frame and applies the returned gain to the mixer master gain.
struct AudioFocusMute {
    bool enabled = false;
    bool muted = false;
    float savedGain = 1.0f;

    // currentGain: the mixer's present master gain. Returns the gain to set, or a negative
    // value when the gain must not be touched.
    float update(bool unfocused, float currentGain) {
        if (enabled && unfocused) {
            if (muted) return -1.0f;
            savedGain = currentGain;
            muted = true;
            return 0.0f;
        }
        if (muted) {   // refocused, or the feature was switched off while muted
            muted = false;
            return savedGain;
        }
        return -1.0f;
    }
};
