#include "doctest.h"
#include "../../GameOS/gameos/audio_device_pick.h"

TEST_CASE("audioPickDevice: exact match, missing name and empty name") {
    const std::vector<std::string> names{"Speakers", "Headphones"};
    CHECK(audioPickDevice(names, "Headphones") == std::optional<size_t>(1));
    CHECK(audioPickDevice(names, "Speakers") == std::optional<size_t>(0));
    CHECK(audioPickDevice(names, "USB DAC") == std::nullopt);
    CHECK(audioPickDevice(names, "") == std::nullopt);
    CHECK(audioPickDevice({}, "Speakers") == std::nullopt);
}
