#include "doctest.h"
#include "terrain_gi.h"
#include <algorithm>

TEST_CASE("terrain GI transports sky and bounded first-hit colour into a valley") {
    using namespace mc2terrain::gi;
    std::vector<float> grid(49);
    std::vector<uint8_t> colour{255, 0, 0, 255};
    Source src{grid, 7, 448, colour, 1, 1, -448, 448, 768};
    const auto cook = [&] { return bake(src, 5, 128); };
    const auto centre = [](const auto& data, size_t channel) {
        uint16_t value;
        std::memcpy(&value, data.data() + sizeof(Header) + 12*8 + channel*2, 2);
        return value;
    };
    const auto flat = cook();
    CHECK(centre(flat, 3) == 0x3c00);
    CHECK(centre(flat, 0) == 0);
    for (size_t i = 0; i < grid.size(); ++i) grid[i] = 16.f * (i%7);
    CHECK(centre(cook(), 3) == 0x3c00);
    std::fill(grid.begin(), grid.end(), 0.f);
    for (int y = 0; y < 7; ++y)
        for (int x = 0; x < 7; ++x)
            if (x < 2 || x > 4 || y < 2 || y > 4) grid[y*7+x] = 384;
    CHECK(validatedSide(flat, src) == 0);
    auto red = cook();
    CHECK(validatedSide(red, src) == 5);
    CHECK(red == cook());
    CHECK(centre(red, 3) < 0x3c00);
    CHECK(centre(red, 0) > 0);
    CHECK(centre(red, 0) <= 0x3666); // half(0.4)
    CHECK(centre(red, 1) == 0);
    CHECK(centre(red, 2) == 0);
    colour[1] = colour[2] = 255;
    CHECK(validatedSide(red, src) == 0);
    auto neutral = cook();
    CHECK(centre(neutral, 0) == centre(neutral, 1));
    CHECK(centre(neutral, 0) == centre(neutral, 2));
    neutral.back() ^= 1;
    CHECK(validatedSide(neutral, src) == 0);
    neutral.pop_back();
    CHECK(validatedSide(neutral, src) == 0);
    std::fill(colour.begin(), colour.end(), 0);
    CHECK(centre(cook(), 0) == 0);
}
