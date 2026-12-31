#include "doctest.h"
#include "../../gui/ImageCrop.h"

using namespace mc2::ui;

TEST_CASE("image crop: the pilot portrait shows the whole photo at every shipped picture size") {
    for (const int size : {128, 256, 512, 1024}) {   // stock 128, release 512 (0.2.2 cut 92x128 of the 512: a zoomed corner)
        CAPTURE(size);
        const auto uv = cropUvs(kPilotPortrait, size, size, 1, kPilotPortraitSheet);
        CHECK(uv.u1 == 0); CHECK(uv.v1 == 0);
        CHECK(uv.u2 == doctest::Approx(92.0f / 128)); CHECK(uv.v2 == 1);
    }
}

TEST_CASE("image crop: icons keep their cell on a sharper sheet") {
    const ImageCrop weapon{0, 0, 2 * 48, 3 * 32}, rank{45, 96, 15, 15};
    for (const auto& c : {weapon, rank}) for (const int scale : {1, 2, 4}) {
        CAPTURE(scale);
        const auto stock = cropUvs(c, 256, 128), uv = cropUvs(c, 256 * scale, 128 * scale, sheetScale(256 * scale, 128 * scale, 256, 128));
        CHECK(uv.u1 == stock.u1); CHECK(uv.v1 == stock.v1); CHECK(uv.u2 == stock.u2); CHECK(uv.v2 == stock.v2);
    }
}

TEST_CASE("image crop: only a whole and equal multiple counts as a sharper sheet; a crop never leaves it") {
    CHECK(sheetScale(512, 512, 128, 128) == 4);
    CHECK(sheetScale(512, 256, 128, 128) == 1);
    CHECK(sheetScale(192, 192, 128, 128) == 1);
    CHECK(sheetScale(64, 64, 128, 128) == 1);
    CHECK(sheetScale(128, 128, 0, 0) == 1);
    const auto over = cropUvs({200, 0, 100, 400}, 256, 256);
    CHECK(over.u2 == 1); CHECK(over.v2 == 1);
    CHECK(cropUvs({0, 0, 0, 0}, 256, 256).u2 == 1);   // no crop: the whole picture
}
