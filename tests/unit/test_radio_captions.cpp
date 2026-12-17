// ACCESS-01 slice 2: caption lines for pilot radio calls (code/radio_captions.h) and where the HUD box sits. Offline,
// header-only; the gamesound.cpp hook and the ImGui draw are proved in game (Captions option on), not here.
#include "doctest.h"
#include "../../code/radio_captions.h"

#include <string>

using namespace mc2::captions;

TEST_CASE("radio captions: every call but the callsign prefix has a line") {
    for (long id = 0; id < RADIO_MESSAGE_COUNT; ++id) {
        CAPTURE(id);
        if (id == RADIO_CALLSIGN) CHECK(std::string(radioLine(id)).empty());
        else CHECK_FALSE(std::string(radioLine(id)).empty());
    }
    CHECK(std::string(radioLine(-1)).empty());
    CHECK(std::string(radioLine(RADIO_MESSAGE_COUNT)).empty());
    CHECK(std::string(radioLine(RADIO_UNDER_ATTACK)) == "Under attack!");
}

TEST_CASE("radio captions: the pilot is the speaker; a callsign-only call is never queued") {
    CHECK(label(radioCaption("Bonehead", RADIO_UNDER_ATTACK)) == "Bonehead: Under attack!");
    CHECK(label(radioCaption(nullptr, RADIO_AMMO_OUT)) == "Out of ammo!");
    Queue q;
    CHECK_FALSE(q.push(radioCaption("Bonehead", RADIO_CALLSIGN)));
    CHECK(q.current() == nullptr);
    CHECK(q.push(radioCaption("Bonehead", RADIO_ACK)));
    REQUIRE(q.current() != nullptr);
    CHECK(q.current()->speaker == "Bonehead");
}

TEST_CASE("radio captions: the box is centred above the bottom HUD block and stays on screen") {
    for (const float h : {1080.f, 2160.f}) {
        const float w = h * 16.f / 9.f;
        const Box b = captionBox(w, h, 400.f, 30.f);
        CHECK((b.x0 + b.x1) * 0.5f == doctest::Approx(w * 0.5f));
        CHECK(b.y1 <= h * 0.75f);
        CHECK(b.y1 - b.y0 == doctest::Approx(30.f + 2.f * kPad));
        const Box wide = captionBox(w, h, w * 2.f, 30.f);
        CHECK(wide.x0 == 0.f);
    }
}

TEST_CASE("radio captions: the HUD reads one queue") {
    CHECK(&hudQueue() == &hudQueue());
}
