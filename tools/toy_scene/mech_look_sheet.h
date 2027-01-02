// tools/toy_scene/mech_look_sheet.h
//
// The pure parts of the animation look sheet (toy_mech_anim.cpp, --mech-look-sheet): the game's normal camera as numbers, the
// projection of a world point through it, the pictures laid side by side, and the table line of one cell. No window, no engine.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace mc2look {

// The stock perspective preset of a mission (mclib/camera.cpp kCameraPresets[0]: 40 degrees across; camera_internal.h
// NORM_PERSPECTIVE: 35 degrees of pitch; Camera::AltitudeDefault: 1200 world units from the target along the view).
inline constexpr float kHfovDeg = 40.0f, kPitchDeg = 35.0f, kDistanceWu = 1200.0f;
inline constexpr float kLowPitchDeg = 12.0f;
inline constexpr float kYawRad = 0.78539816f;   // the game camera turns freely: a three-quarter view, so travel is neither along nor across the view
inline constexpr int kWidth = 3840, kHeight = 2160;
inline constexpr int kPictures = 8, kTile = 256;

struct View {
    float hfovDeg = kHfovDeg, pitchDeg = kPitchDeg, distanceWu = kDistanceWu, yawRad = kYawRad;
    int w = kWidth, h = kHeight;
};
inline View normalView() { return {}; }
inline View lowView() { View v; v.pitchDeg = kLowPitchDeg; return v; }

struct Px {
    float x = 0, y = 0;   // pixels, y down
};

inline float focalPx(const View& v) { return 0.5f * float(v.w) / std::tan(0.5f * v.hfovDeg * 0.01745329252f); }

// A point given as its offset from the view's target, in the game's world axes (x, y on the ground, z up), through the orbit the toy
// uses (ToySceneHost.h OrbitCamera::view).
inline Px project(const View& v, float gx, float gy, float gz) {
    const float p = v.pitchDeg * 0.01745329252f, sp = std::sin(p), cp = std::cos(p), sy = std::sin(v.yawRad), cy = std::cos(v.yawRad);
    const float right = gx * cy - gy * sy;
    const float up = -gx * sp * sy - gy * sp * cy + gz * cp;
    const float depth = v.distanceWu - (gx * cp * sy + gy * cp * cy + gz * sp);
    const float f = focalPx(v);
    return {0.5f * float(v.w) + f * right / depth, 0.5f * float(v.h) - f * up / depth};
}

// Pixels of one metre stood upright at the target; across: one metre on the ground across the view.
inline float pixelsPerMetre(const View& v, float wuPerMetre) { return focalPx(v) * wuPerMetre * std::cos(v.pitchDeg * 0.01745329252f) / v.distanceWu; }
inline float pixelsPerMetreAcross(const View& v, float wuPerMetre) { return focalPx(v) * wuPerMetre / v.distanceWu; }
inline float pixelsOf(float metres, float pixelsPerMetreHere) { return metres * pixelsPerMetreHere; }

// ---- pictures ----------------------------------------------------------------------------------------------------------------
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;   // top row first
    Image() = default;
    Image(int width, int height, uint8_t grey = 0) : w(width), h(height), rgb(size_t(width) * size_t(height) * 3, grey) {}
};

inline void paste(Image& dst, const Image& src, int x0, int y0) {
    for (int y = 0; y < src.h; ++y) {
        const int dy = y0 + y;
        if (dy < 0 || dy >= dst.h) continue;
        for (int x = 0; x < src.w; ++x) {
            const int dx = x0 + x;
            if (dx < 0 || dx >= dst.w) continue;
            std::copy_n(src.rgb.begin() + (size_t(y) * size_t(src.w) + size_t(x)) * 3, 3, dst.rgb.begin() + (size_t(dy) * size_t(dst.w) + size_t(dx)) * 3);
        }
    }
}

// The pictures of one strip side by side at their true size; the other folder's strip stands on the left.
inline Image layoutStrip(const std::vector<Image>& tiles, const std::vector<Image>& base, int tileW, int tileH) {
    Image out(int(tiles.size() + base.size()) * tileW, tileH);
    int x = 0;
    for (const auto* list : {&base, &tiles})
        for (const auto& t : *list) { paste(out, t, x, 0); x += tileW; }
    return out;
}

inline Image stackV(const Image& a, const Image& b) {
    Image out(std::max(a.w, b.w), a.h + b.h);
    paste(out, a, 0, 0);
    paste(out, b, 0, a.h);
    return out;
}
inline Image joinH(const std::vector<Image>& cells) {
    int w = 0, h = 0;
    for (const auto& c : cells) { w += c.w; h = std::max(h, c.h); }
    Image out(w, h);
    int x = 0;
    for (const auto& c : cells) { paste(out, c, x, 0); x += c.w; }
    return out;
}

// A grey cell with the words "not driven" (5 x 7 letters, 4 times their size).
inline Image notDrivenCell(int w, int h) {
    static const char* glyph[][7] = {
        {"#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"},   // n
        {".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."},   // o
        {".#...", "####.", ".#...", ".#...", ".#...", ".#..#", "..##."},   // t
        {"....#", "....#", ".####", "#...#", "#...#", "#...#", ".####"},   // d
        {"#.##.", "##..#", "#....", "#....", "#....", "#....", "#...."},   // r
        {"..#..", ".....", ".##..", "..#..", "..#..", "..#..", ".###."},   // i
        {"#...#", "#...#", "#...#", "#...#", ".#.#.", ".#.#.", "..#.."},   // v
        {".###.", "#...#", "#####", "#....", "#....", "#...#", ".###."},   // e
    };
    const int order[] = {0, 1, 2, -1, 3, 4, 5, 6, 7, 0};   // n o t _ d r i v e n
    Image img(w, h, 120);
    const int scale = 4, cell = 6 * scale;
    const int count = int(std::size(order));
    const int x0 = (w - count * cell) / 2, y0 = (h - 7 * scale) / 2;
    for (int k = 0; k < count; ++k) {
        if (order[k] < 0) continue;
        for (int gy = 0; gy < 7; ++gy)
            for (int gx = 0; gx < 5; ++gx) {
                if (glyph[order[k]][gy][gx] != '#') continue;
                for (int sy = 0; sy < scale; ++sy)
                    for (int sx = 0; sx < scale; ++sx) {
                        const int x = x0 + k * cell + gx * scale + sx, y = y0 + gy * scale + sy;
                        if (x < 0 || x >= w || y < 0 || y >= h) continue;
                        uint8_t* p = img.rgb.data() + (size_t(y) * size_t(w) + size_t(x)) * 3;
                        p[0] = p[1] = p[2] = 235;
                    }
            }
    }
    return img;
}

// ---- the table ---------------------------------------------------------------------------------------------------------------
struct Cell {
    std::string mech, row, note;
    bool driven = false;
    std::optional<double> slideMetres, slidePixels, jumpPixels, heightPixels;   // empty: not measured, never 0
};

inline const char* tableHeader() { return "mech\trow\tdriven\tslide_m\tslide_px\tjump_px\theight_px\tnote"; }

inline std::string tableLine(const Cell& c) {
    const auto field = [](const std::optional<double>& v, int digits) {
        if (!v) return std::string();
        char b[48];
        std::snprintf(b, sizeof b, "%.*f", digits, *v);
        return std::string(b);
    };
    const bool measured = c.driven;
    return c.mech + "\t" + c.row + "\t" + (c.driven ? "yes" : "no") + "\t" + (measured ? field(c.slideMetres, 3) : "") + "\t" + (measured ? field(c.slidePixels, 1) : "") + "\t" +
           (measured ? field(c.jumpPixels, 1) : "") + "\t" + (measured ? field(c.heightPixels, 0) : "") + "\t" + c.note;
}

// A new folder or nothing: an existing one (another run's pictures) is never written into.
inline bool reserveOutput(const std::filesystem::path& dir) {
    std::error_code ec;
    if (std::filesystem::exists(dir, ec) || ec) return false;
    return std::filesystem::create_directories(dir, ec) && !ec;
}

}  // namespace mc2look
