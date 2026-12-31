// ACCESS-09 audio accessibility: mono downmix and UI sounds volume (mclib/access_audio.h).
#include "doctest.h"
#include "../../mclib/access_audio.h"
#include "../../GuiRuntime/GraphicsPanelModel.h"
#include <cstring>

namespace ma = mc2::access;
namespace gp = mc2::options::gfxpanel;
namespace mo = mc2::options;

TEST_CASE("access audio/mono downmix: each stereo frame becomes the mean of its channels, partial frames and mono untouched") {
    float st[] = {1.0f, 0.0f, -0.5f, 0.5f, 0.25f};   // two frames + one stray float
    ma::downmixToMono(st, 5, 2);
    CHECK(st[0] == 0.5f); CHECK(st[1] == 0.5f);
    CHECK(st[2] == 0.0f); CHECK(st[3] == 0.0f);
    CHECK(st[4] == 0.25f);
    float mono[] = {0.3f, -0.7f};
    ma::downmixToMono(mono, 2, 1);
    CHECK(mono[0] == 0.3f); CHECK(mono[1] == -0.7f);
    float six[] = {6.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};   // 5.1: one frame
    ma::downmixToMono(six, 6, 6);
    for (float s : six) CHECK(s == 1.0f);
    ma::downmixToMono(nullptr, 4, 2);   // no crash
}

TEST_CASE("access audio/UI sounds are the interface clicks, not the battle; gain 1 everywhere at the default") {
    CHECK(LOG_UNREADY == 115);
    CHECK(LOG_DIGITALHIGHLIGHT == 100);
    CHECK(ma::isUiSound(LOG_DIGITALHIGHLIGHT));
    CHECK(ma::isUiSound(LOG_UNREADY));
    for (unsigned long id : {15ul, 17ul, 46ul, 57ul, 59ul, 64ul, 65ul, 71ul, 89ul, 90ul, 98ul, 113ul}) CHECK_MESSAGE(ma::isUiSound(id), id);
    for (unsigned long id : {0ul, 1ul, 3ul, 12ul, 13ul, 18ul, 19ul, 20ul, 34ul, 60ul, 61ul, 76ul, 77ul, 99ul, 105ul, 116ul}) CHECK_MESSAGE(!ma::isUiSound(id), id);
    const mo::RenderOptions d;
    CHECK(d.uiSoundVolume == 1.0f);
    CHECK_FALSE(d.monoAudio);
    CHECK(ma::uiSoundGain(57, d.uiSoundVolume) == 1.0f);   // default: playDigitalSample skips the multiply
    CHECK(ma::uiSoundGain(57, 0.25f) == 0.25f);
    CHECK(ma::uiSoundGain(12, 0.25f) == 1.0f);              // weapon fire keeps the effects volume
    CHECK(ma::uiSoundGain(57, 1.5f) == 1.0f);
    CHECK(ma::uiSoundGain(57, -1.0f) == 0.0f);
}

TEST_CASE("access audio/the two rows sit on the ACCESSIBILITY page AUDIO AND CONTROLS column, slider spans the option range") {
    for (const char* key : {"MonoAudio", "UiSoundVolume"}) {
        const gp::Row* found = nullptr;
        for (const auto& row : gp::kRows) if (std::strcmp(row.key, key) == 0) found = &row;
        REQUIRE_MESSAGE(found != nullptr, key);
        CHECK(found->section == gp::Section::AccessControls);
        if (found->ctl == gp::Ctl::Slider) { CHECK(found->lo == 0.0f); CHECK(found->hi == 1.0f); }
    }
}
