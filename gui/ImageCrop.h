#pragma once
// Cutting an icon or portrait out of a picture sheet, pure (tests/unit/test_image_crop.cpp). A crop is written in the texels of the
// stock sheet; players and the release install sharper copies of the same sheet, and the crop must not move with their size.
#include <algorithm>

namespace mc2::ui {
struct ImageCrop { int x, y, w, h; };
struct CropUvs { float u1 = 0, v1 = 0, u2 = 1, v2 = 1; };

// How many times wider and higher the installed picture is than the stock one; 1 = not a whole, equal multiple in both.
constexpr int sheetScale(int width, int height, int stockWidth, int stockHeight) {
    if (stockWidth <= 0 || stockHeight <= 0 || width < stockWidth || width % stockWidth || height % stockHeight) return 1;
    return width / stockWidth == height / stockHeight ? width / stockWidth : 1;
}

// sheet > 0: the side of the square stock sheet the crop was written for. Otherwise the loaded size, over `scale` for a crop in stock
// texels on a picture `scale` times as large.
constexpr CropUvs cropUvs(ImageCrop c, int width, int height, int scale = 1, int sheet = 0) {
    if (sheet > 0) width = height = sheet, scale = 1;
    if (c.w <= 0 || c.h <= 0 || width <= 0 || height <= 0) return {};
    const float w = float(width) / float(std::max(scale, 1)), h = float(height) / float(std::max(scale, 1));
    return {std::min(float(c.x) / w, 1.0f), std::min(float(c.y) / h, 1.0f), std::min(float(c.x + c.w) / w, 1.0f), std::min(float(c.y + c.h) / h, 1.0f)};
}

// The pilot photo: 92 of the 128 texels of MCL_PR_<name>.tga, the rest is colour key.
inline constexpr ImageCrop kPilotPortrait{0, 0, 92, 128};
inline constexpr int kPilotPortraitSheet = 128;
}
