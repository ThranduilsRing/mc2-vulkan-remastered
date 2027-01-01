// Sound API arithmetic: channel gain, stereo pan, and the video PCM ring.
#include "doctest.h"
#include "gameos/gameos_sound_mix.h"

#include <cstdint>
#include <vector>

using namespace gosmix;

TEST_CASE("sound mix: volume knob maps to track gain")
{
    CHECK(volumeToTrackGain(0.0f) == 0.0f);
    CHECK(volumeToTrackGain(-3.0f) == 0.0f);
    // 254/128 > 1, so the mixer ceiling is reached before the knob tops out (at 128/254).
    CHECK(volumeToTrackGain(1.0f) == doctest::Approx(50.0f / 128.0f));
    CHECK(volumeToTrackGain(7.0f) == doctest::Approx(50.0f / 128.0f));
    CHECK(volumeToTrackGain(128.0f / 254.0f) == doctest::Approx(50.0f / 128.0f));
    CHECK(volumeToTrackGain(0.25f) == doctest::Approx(0.25f * 254.0f / 128.0f * 50.0f / 128.0f));
}

TEST_CASE("sound mix: pan gains")
{
    auto c = panToGains(0.0f);
    CHECK(c.left == 1.0f); CHECK(c.right == 1.0f);
    auto r = panToGains(1.0f);
    CHECK(r.left == 0.0f); CHECK(r.right == 1.0f);
    auto l = panToGains(-1.0f);
    CHECK(l.left == 1.0f); CHECK(l.right == 0.0f);
    auto h = panToGains(0.5f);
    CHECK(h.left == doctest::Approx(127.0f / 255.0f)); CHECK(h.right == 1.0f);
    auto nh = panToGains(-0.5f);
    CHECK(nh.right == doctest::Approx(127.0f / 255.0f)); CHECK(nh.left == 1.0f);
    // out of range pins to the extremes; non-finite is centre
    CHECK(panToGains(9.0f).left == 0.0f);
    CHECK(panToGains(-9.0f).right == 0.0f);
    CHECK(panToGains(std::nanf("")).left == 1.0f);
    CHECK(panToGains(std::nanf("")).right == 1.0f);
}

TEST_CASE("sound mix: video ring holds two seconds minus one slot")
{
    PcmRing ring;
    ring.configure(100, 2);
    CHECK(ring.capacity() == 402);
    std::vector<std::int16_t> in(1000, 16384);
    CHECK(ring.push({in.data(), 1000}) == 200);   // 401 free slots, whole frames only
    CHECK(ring.push({in.data(), 2}) == 0);
    CHECK(ring.push({}) == 0);
    CHECK(ring.push({in.data(), 0}) == 0);
}

TEST_CASE("sound mix: video ring pops converted samples, then silence")
{
    PcmRing ring;
    ring.configure(10, 2);
    const std::int16_t in[6] = {-32768, 0, 16384, 8192, 32767, 1};
    CHECK(ring.push({in, 6}) == 3);
    float out[10];
    CHECK(ring.pop(std::span<float>(out, 10)) == 3);
    CHECK(out[0] == -1.0f);
    CHECK(out[1] == 0.0f);
    CHECK(out[2] == 0.5f);
    CHECK(out[3] == 0.25f);
    CHECK(out[4] == doctest::Approx(32767.0f / 32768.0f));
    CHECK(out[5] == doctest::Approx(1.0f / 32768.0f));
    for (int i = 6; i < 10; ++i) CHECK(out[i] == 0.0f);
    CHECK(ring.pop(std::span<float>(out, 4)) == 0);
}

TEST_CASE("sound mix: video ring wraps and reports partial frames")
{
    PcmRing ring;
    ring.configure(2, 2);   // 10 slots, 9 usable
    std::int16_t in[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(ring.push({in, 8}) == 4);
    float out[8];
    CHECK(ring.pop(std::span<float>(out, 5)) == 2);   // five samples: two whole frames
    CHECK(ring.push({in, 8}) == 3);   // three free frames; wraps past the end
    CHECK(ring.pop(std::span<float>(out, 8)) == 4);   // 3 left over + 3 new frames: 8 samples
    CHECK(out[0] == doctest::Approx(6.0f / 32768.0f));
}

#include "sound_bank_source.h"

TEST_CASE("sound bank: a reload happens only when a layer serves one of the four files from elsewhere")
{
    mc2::SoundBankSources loaded;
    for (auto& file : loaded)
        file = {true, "mod|a|data/sound", "member"};
    auto now = loaded;
    CHECK_FALSE(mc2::soundBankChanged(loaded, now));

    now = loaded;
    now[2].archive = "mod|b|data/sound";   // one file from another layer
    CHECK(mc2::soundBankChanged(loaded, now));

    now = loaded;
    now[1].member = "other";               // the same archive, another member
    CHECK(mc2::soundBankChanged(loaded, now));

    now = loaded;
    now[3] = {};                           // a file gone
    CHECK(mc2::soundBankChanged(loaded, now));
    CHECK(mc2::soundBankChanged(now, loaded));
}

TEST_CASE("sound bank: the title tune after a switch is the new layers' id, the held one only when theirs cannot be read")
{
    CHECK(mc2::menuTuneAfterSwitch(true, 7, 2) == 7);
    CHECK(mc2::menuTuneAfterSwitch(true, -1, 2) == -1);   // a pack that silences the title
    CHECK(mc2::menuTuneAfterSwitch(false, 7, 2) == 2);
}
