#include "doctest.h"
#include "../../GameOS/gameos/audio_device_pick.h"

TEST_CASE("audioPickDevice: exact match, missing name and empty name") {
    const std::vector<std::string> names{"Speakers", "Headphones"};
    CHECK(audioPickDevice(names, "Headphones") == 1);
    CHECK(audioPickDevice(names, "Speakers") == 0);
    CHECK(audioPickDevice(names, "USB DAC") == -1);
    CHECK(audioPickDevice(names, "") == -1);
    CHECK(audioPickDevice({}, "Speakers") == -1);
}
