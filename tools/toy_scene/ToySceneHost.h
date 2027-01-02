#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace toy_scene {
// Orbit camera in MC2 world space (x east, y north, z elevation), the space the game's terrain, props and mechs live in.
struct OrbitCamera {
    float yaw = 0.6f, elevation = 10.0f, distance = 100.0f;
    std::array<float, 3> target{};
    struct View { std::array<float, 3> eye, right, up; };
    View view() const {
        constexpr float radians = 0.01745329252f;
        const float pitch = std::clamp(elevation, 1.0f, 90.0f) * radians;
        const float sy = std::sin(yaw), cy = std::cos(yaw);
        const float sp = std::sin(pitch), cp = std::cos(pitch);
        const float radius = std::max(distance, 0.1f);
        return {{{target[0] + radius * cp * sy, target[1] + radius * cp * cy, target[2] + radius * sp}},
                {{cy, -sy, 0.0f}}, {{-sp * sy, -sp * cy, cp}}};
    }
};

// Named views for one-command captures. Low angles are first-class: the game camera is 360 degrees of azimuth, 10-90 of elevation.
struct Bookmark { const char* name; float yawDegrees, elevationDegrees, distance; };
inline constexpr Bookmark kBookmarks[] = {
    {"low", 35.0f, 12.0f, 420.0f},
    {"cinematic", -50.0f, 7.0f, 320.0f},
    {"mid", 20.0f, 30.0f, 600.0f},
    {"high", 25.0f, 58.0f, 800.0f},
};

// Scenes: the original mission-shoreline patch plus three synthetic look-iteration scenes. Each owns camera bookmarks so a check
// ("low angle at the lamp", "grazing on the wet sand") is one name.
enum class SceneKind { Patch, NightLamp, Shoreline, Detail, Open };
// noGameFiles: the scene opens no archive and no loose game file, so a public run needs only this code and what it generates.
struct SceneInfo { const char* name; SceneKind kind; const char* preset; const char* camera; bool noGameFiles = false; };
inline constexpr SceneInfo kScenes[] = {
    {"patch", SceneKind::Patch, "day", "low"},
    {"nightlamp", SceneKind::NightLamp, "night", "lamp-low"},
    {"shoreline", SceneKind::Shoreline, "day", "shore-low"},
    {"detail", SceneKind::Detail, "day", "detail-near"},
    // The mission patch with a fixed forest (main.cpp fills in the tree count and radius), seen at the two proof pitches.
    {"vegetation", SceneKind::Patch, "day", "vegetation"},
    {"vegetation-12", SceneKind::Patch, "day", "vegetation-12"},
    {"open", SceneKind::Open, "day", "low", true},
};
inline const SceneInfo* findScene(std::string_view name) {
    for (const auto& scene : kScenes) if (name == scene.name) return &scene;
    return nullptr;
}
struct SceneBookmark { SceneKind scene; Bookmark view; };
inline constexpr SceneBookmark kSceneBookmarks[] = {
    // Night lamp: pole lamp at (0,0), searchlight 170 wu east, the mech loops at 150 wu radius around the pole.
    {SceneKind::NightLamp, {"lamp-low", 30.0f, 8.0f, 330.0f}},      // low and wide: pool, shaft and mech lamp together
    {SceneKind::NightLamp, {"lamp-grazing", 100.0f, 3.5f, 260.0f}}, // grazing: saturation of lit ground at a low angle
    {SceneKind::NightLamp, {"lamp-pulled", 20.0f, 32.0f, 700.0f}},  // pulled back: pool and beam read as one light
    {SceneKind::NightLamp, {"lamp-top", 0.0f, 80.0f, 500.0f}},      // near overhead: the dot pattern of the shadow tiles
    {SceneKind::NightLamp, {"lamp-mech", -40.0f, 10.0f, 150.0f}},   // close on the walking mech (the target follows it)
    // Shoreline: the waterline runs along y = 0 (water to -y); views look along the beach.
    {SceneKind::Shoreline, {"shore-low", 20.0f, 6.0f, 260.0f}},
    {SceneKind::Shoreline, {"shore-grazing", 90.0f, 2.5f, 220.0f}},
    {SceneKind::Shoreline, {"shore-mid", 10.0f, 28.0f, 380.0f}},
    {SceneKind::Shoreline, {"shore-high", 0.0f, 70.0f, 520.0f}},
    // Detail: a ground patch near, mid and at a grazing angle.
    {SceneKind::Detail, {"detail-near", 0.0f, 35.0f, 90.0f}},
    {SceneKind::Detail, {"detail-mid", 30.0f, 28.0f, 260.0f}},
    {SceneKind::Detail, {"detail-grazing", 60.0f, 4.0f, 180.0f}},
    {SceneKind::Detail, {"detail-far", 0.0f, 20.0f, 700.0f}},
    // Vegetation: the forest seen from its edge to its middle at the proof angle and at a low one.
    {SceneKind::Patch, {"vegetation", 25.0f, 25.0f, 500.0f}},
    {SceneKind::Patch, {"vegetation-12", 25.0f, 12.0f, 500.0f}},
};

inline const Bookmark* findBookmark(std::string_view name) {
    for (const auto& bookmark : kBookmarks) if (name == bookmark.name) return &bookmark;
    for (const auto& entry : kSceneBookmarks) if (name == entry.view.name) return &entry.view;
    return nullptr;
}

// A bookmark name, or "yaw,elevation,distance" in degrees and world units.
inline bool parseCameraSpec(std::string_view spec, OrbitCamera& camera) {
    constexpr float radians = 0.01745329252f;
    if (const auto* bookmark = findBookmark(spec)) {
        camera.yaw = bookmark->yawDegrees * radians;
        camera.elevation = bookmark->elevationDegrees;
        camera.distance = bookmark->distance;
        return true;
    }
    float v[3]{};
    const std::string text(spec);
    if (std::sscanf(text.c_str(), "%f,%f,%f", v, v + 1, v + 2) != 3 || !(v[2] > 0.0f)) return false;
    camera.yaw = v[0] * radians;
    camera.elevation = v[1];
    camera.distance = v[2];
    return true;
}

// Deterministic terrain of the synthetic scenes (MC2 world units relative to the scene's water datum; x east, y north). Closed forms:
// the same pixels on every run and no data files.
// Night lamp: a plateau around the lamps, an 8 degree fall to the west, a rise to the north-east.
inline float nightLampHeight(float x, float y) {
    const float fall = std::clamp((-x - 120.0f) / 280.0f, 0.0f, 1.0f);
    const float rise = std::clamp((y + x * 0.5f - 160.0f) / 300.0f, 0.0f, 1.0f);
    return -fall * fall * 60.0f + rise * rise * 36.0f;
}
// Shoreline: a beach of 6 percent rising from the waterline (y < 0 is under water), a berm and a gentle back slope.
inline float shorelineHeight(float x, float y) {
    const float ripple = 0.6f * std::sin(x * 0.045f) * std::sin(y * 0.05f);
    if (y < 0.0f) return std::max(-48.0f, y * 0.22f) + ripple * 0.3f;
    return std::min(y * 0.06f, 9.0f) + std::clamp((y - 150.0f) * 0.05f, 0.0f, 14.0f) + ripple;
}
// Detail: near flat with a long swell, so the grazing view has a horizon and a macro slope for the detail normals to ride on.
inline float detailHeight(float x, float y) {
    return 2.2f * std::sin(x * 0.008f + 0.7f) * std::sin(y * 0.006f) + 0.004f * (y + x * 0.3f);
}
inline float sceneHeight(SceneKind kind, float x, float y) {
    switch (kind) {
    case SceneKind::NightLamp: return nightLampHeight(x, y);
    case SceneKind::Shoreline: return shorelineHeight(x, y);
    case SceneKind::Detail: return detailHeight(x, y);
    case SceneKind::Open: return shorelineHeight(x, y);   // land, a beach and water in one view
    default: return 0.0f;
    }
}

// Images the open scene makes in memory instead of reading the game's textures: RGBA8, side x side, a pure function of its arguments.
enum class ImageKind { Flat, Checker, Noise };
inline std::vector<unsigned char> generatedImage(ImageKind kind, int side, unsigned seed) {
    std::vector<unsigned char> rgba(size_t(std::max(side, 0)) * size_t(std::max(side, 0)) * 4);
    const unsigned char a[3] = {(unsigned char)(seed & 255u), (unsigned char)((seed >> 8) & 255u), (unsigned char)((seed >> 16) & 255u)};
    unsigned state = seed | 1u;
    for (size_t i = 0; i < rgba.size() / 4; ++i) {
        const int x = int(i % size_t(side)), y = int(i / size_t(side));
        const bool odd = ((x >> 2) + (y >> 2)) & 1;   // cells of 4 texels
        unsigned char* px = &rgba[i * 4];
        for (int c = 0; c < 3; ++c) {
            state ^= state << 13; state ^= state >> 17; state ^= state << 5;
            px[c] = kind == ImageKind::Noise ? (unsigned char)(state & 255u) : kind == ImageKind::Checker && odd ? (unsigned char)(255 - a[c]) : a[c];
        }
        px[3] = 255;
    }
    return rgba;
}

// The lamp mech's loop: a circle of `radius` around (cx, cy) at `speed` wu/s. Heading in radians, 0 = +x, counter-clockwise.
struct MechPose { float x, y, heading; };
inline MechPose mechLoopPose(float seconds, float cx, float cy, float radius, float speed) {
    const float angle = radius > 0.0f ? seconds * speed / radius : 0.0f;
    return {cx + radius * std::cos(angle), cy + radius * std::sin(angle), angle + 1.57079632679f};
}

// Wave phase: step N of M is the shoreline clock at N/M of one swash cycle (seconds); swashSpeed is the engine's radians per second.
inline float wavePhaseSeconds(int step, int steps, float swashSpeed) {
    const float period = swashSpeed > 1e-4f ? 6.28318530718f / swashSpeed : 6.0f;
    const int n = steps > 0 ? steps : 8;
    return period * float(((step % n) + n) % n) / float(n);
}

// The same clock from a fraction of one swash cycle (0, 0.25, 0.5, 0.75; 1 wraps to 0).
inline float wavePhaseFraction(float fraction, float swashSpeed) {
    const float period = swashSpeed > 1e-4f ? 6.28318530718f / swashSpeed : 6.0f;
    return period * (fraction - std::floor(fraction));
}

// Lighting presets are the inputs a mission's camera publishes: sun pitch/yaw in degrees, sun and ambient bytes, night state.
struct LightPreset {
    const char* name;
    float pitch, yaw;
    unsigned char sun[3], ambient[3];
    bool night;
    float nightFactor;
    bool explicitDir = false;   // equivalence preset: the mission's own sun direction and flat light, not derived from pitch/yaw
    float dir[3] = {0, 0, 1};
    float flat[3] = {1, 1, 1};
};
inline constexpr LightPreset kPresets[] = {
    {"day", 52.0f, 35.0f, {255, 244, 224}, {62, 70, 86}, false, 0.0f},
    {"dusk", 27.0f, 120.0f, {255, 170, 110}, {40, 44, 66}, false, 0.0f},
    {"night", 40.0f, 200.0f, {34, 44, 84}, {14, 18, 34}, true, 1.0f},
    // mc2_01 as the mission publishes it (TERRAIN_LIGHT_DUMP): unit sun direction and flat light, for toy-vs-mission equivalence runs.
    {"mc2_01", 52.0f, 35.0f, {255, 250, 240}, {60, 65, 75}, false, 0.0f, true, {0.444f, 0.658f, 0.608f}, {0.884f, 0.884f, 0.865f}},
};

inline const LightPreset* findPreset(std::string_view name) {
    for (const auto& preset : kPresets) if (name == preset.name) return &preset;
    return nullptr;
}

// Coordinates that reach groundAt() index the height grid after an int conversion: NaN/inf there is undefined behaviour, so every
// command-line coordinate is checked before it is stored.
inline bool allFinite(const float* values, int count) {
    for (int i = 0; i < count; ++i) if (!std::isfinite(values[i])) return false;
    return true;
}

// A screenshot proves THIS run only when the output was requested, exists, and the run reached the frame the dump is armed for
// (a stale file from an earlier run, or a run that ended before --capture-at, must not pass).
inline bool screenshotProvesThisRun(bool requested, bool fileExists, bool captureFrameReached) {
    return !requested || (fileExists && captureFrameReached);
}

// The PPM the screenshot dump writes for --capture: capture + ".ppm". A truth capture (truthFrames > 0) has none: it reads the scene image, and the dump
// deletes its path at start, so any screenshot path (even an explicit --screenshot that aliases the capture) is dropped.
inline std::string captureScreenshotPath(const std::string& capture, int truthFrames) {
    return truthFrames > 0 ? std::string() : capture + ".ppm";
}

// Puts `bytes` at `path` only when every byte was written and the file closed cleanly. They go to a temporary file made here (a name that does not exist yet,
// created exclusively, so an earlier file, directory or another capture's temporary is never opened, and the name is never `path` itself) and replace `path` by
// rename; an earlier file at `path` survives a failed write. Test seams: `failAfter` stops the write after that many bytes as a full disk would, `failClose`
// makes the close fail.
inline bool replaceFile(const std::string& path, const std::vector<unsigned char>& bytes, size_t failAfter = static_cast<size_t>(-1), bool failClose = false) {
    namespace fs = std::filesystem;
    static unsigned serial = 0;
    std::string tmp;
    std::FILE* out = nullptr;
    for (int attempt = 0; attempt < 64 && !out; ++attempt) {
        tmp = path + "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() ^ (static_cast<long long>(++serial) << 20)) + ".tmp";
        std::error_code probe;
        if (tmp != path && !fs::exists(fs::symlink_status(tmp, probe))) out = std::fopen(tmp.c_str(), "wxb");   // x: fail when it exists (C11; the UCRT wants it right after w)
    }
    if (!out) return false;
    const size_t n = std::min(bytes.size(), failAfter);
    bool ok = n == 0 || std::fwrite(bytes.data(), 1, n, out) == n;
    ok = std::fflush(out) == 0 && ok;
    ok = (std::fclose(out) == 0 && !failClose) && ok && n == bytes.size();
    std::error_code ec;
    if (ok) fs::rename(tmp, path, ec);
    if (!ok || ec) { fs::remove(tmp, ec); return false; }
    return true;
}
} // namespace toy_scene
