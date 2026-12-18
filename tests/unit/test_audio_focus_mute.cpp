#include "doctest.h"
#include "../../GameOS/gameos/audio_focus_mute.h"

TEST_CASE("audioFocusMute: unfocus sets gain 0, refocus restores the exact previous gain") {
    AudioFocusMute m;
    m.enabled = true;
    CHECK(m.update(false, 0.37f) < 0.0f);
    CHECK(m.update(true, 0.37f) == 0.0f);
    CHECK(m.update(true, 0.0f) < 0.0f);      // stays muted, no re-save of the 0 gain
    CHECK(m.update(false, 0.0f) == 0.37f);
    CHECK(m.update(false, 0.37f) < 0.0f);
}

TEST_CASE("audioFocusMute: disabled never touches the gain") {
    AudioFocusMute m;
    CHECK(m.update(true, 0.5f) < 0.0f);
    CHECK(m.update(false, 0.5f) < 0.0f);
    CHECK_FALSE(m.muted);
}

TEST_CASE("audioFocusMute: switching off while muted restores the gain") {
    AudioFocusMute m;
    m.enabled = true;
    CHECK(m.update(true, 0.8f) == 0.0f);
    m.enabled = false;
    CHECK(m.update(true, 0.0f) == 0.8f);
}
