#include "ToySceneHost.h"
#include "Gates/gate_cold.h"
#include "gameos.hpp"
#include "gos_render.h"
#include "gos_host_vk.h"
#include "gos_postprocess.h"
#include "gos_mech_batcher.h"
#include "gos_static_prop_batcher.h"
#include "mclib/prop_light_contract.h"
#include "vulkan_context.h"
#include "engine_present_vk.h"
#include "tune_mode_state.h"
#include "vulkan_terrain_island.h"
#include "vulkan_color_prop_island.h"
#include "vulkan_mech_island.h"
#include "vulkan_shadow_island_live.h"
#include "vulkan_water_island.h"
#include "visual_tuning_profile.h"
#include "mclib/msl.h"
#include "mclib/fastfile.h"
#include "mclib/packet.h"
#include "mclib/inifile.h"
#include "mclib/vertex.h"
#include "mclib/texture_assets.h"
#include "RenderCore/FramePackets.h"
#include "GuiRuntime/GraphicsOptionsWindow_internal.h"
#include "GuiRuntime/GuiRuntime.h"
#include "GuiRuntime/TuneMode.h"
#include "gos_terrain_lighting.h"
#include "vk_render_infra.h"
#include "utils/terrain_daylight.h"
#include "mclib/lighting_state.h"
#include "RenderCore/axis_convert.h"
#include <zlib.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <glm/gtc/matrix_transform.hpp>
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <array>
#include <algorithm>
#include <memory>
#include <optional>

extern void gos_CreateRenderer(graphics::RenderWindowHandle, int, int);
extern void gos_DestroyRenderer();
extern void gos_SetPropLightContract(const float*, const float*, float, const float*);
void gos_SetNightState(bool isNight, float nightFactor);
void gos_SetTerrainDaylightLevel(float level);
extern uint32_t g_mc2RenderFrame;
extern FastFile** fastFiles;
extern long maxFastFiles;
extern long turn;

namespace {
struct StockArchives {
    StockArchives() {
        maxFastFiles = 3;
        fastFiles = static_cast<FastFile**>(std::calloc(maxFastFiles, sizeof(*fastFiles)));
        if (fastFiles) {
            for (const auto* path : {"mission.fst", "tgl.fst", "textures.fst"})
                if (std::filesystem::is_regular_file(path)) FastFileInit(path);
        }
    }
    ~StockArchives() { FastFileFini(); }
};

constexpr int kPatchSide = 9;
constexpr float kTerrainStep = 128.f;
constexpr float kHalfMap = (kPatchSide - 1) * kTerrainStep * .5f;
using PatchHeights = std::array<float, kPatchSide * kPatchSide>;
bool loadTerrainPatch(PatchHeights& heights, float& heightDatum) {
    PacketFile mission;
    if (mission.open("data/missions/mc2_01.pak") != NO_ERR || mission.seekPacket(0) != NO_ERR)
        return false;
    const int bytes = mission.getPacketSize();
    if (bytes <= 0 || bytes % sizeof(PostcompVertex) != 0) return false;
    const int count = bytes / sizeof(PostcompVertex);
    const int side = static_cast<int>(std::sqrt(count));
    constexpr int centerX = 72, centerY = 33; // shoreline in mc2_01
    if (side <= centerX + kPatchSide / 2 || side > 2048 || side * side != count) return false;
    std::vector<PostcompVertex> vertices(count);
    if (mission.readPacket(0, reinterpret_cast<unsigned char*>(vertices.data())) != bytes) return false;
    const int firstX = centerX - kPatchSide / 2, firstY = centerY - kPatchSide / 2;
    heightDatum = vertices[centerY * side + centerX].elevation;
    for (int y = 0; y < kPatchSide; ++y)
        for (int x = 0; x < kPatchSide; ++x)
            heights[y * kPatchSide + x] = vertices[(firstY + y) * side + firstX + x].elevation - heightDatum;
    return true;
}

struct PatchWater {
    std::vector<WaterStream::WaterRecipe> recipes;
    std::array<gos_terrain_lighting::GpuTerrainVertexInput, kPatchSide * kPatchSide> vertices{};
    std::array<uint64_t, kPatchSide * kPatchSide> revisions{};
    float elevation = 0, alphaDepth = 1;
    DWORD alphaShallow = 0, alphaMiddle = 0, alphaDeep = 0;

    void load(const PatchHeights& heights, float heightDatum) {
        FitIniFile fit;
        if (fit.open("data/missions/mc2_01.fit") != NO_ERR || fit.seekBlock("Water") != NO_ERR ||
            fit.readIdFloat("Elevation", elevation) != NO_ERR || fit.readIdFloat("AlphaDepth", alphaDepth) != NO_ERR ||
            fit.readIdULong("AlphaShallow", alphaShallow) != NO_ERR ||
            fit.readIdULong("AlphaMiddle", alphaMiddle) != NO_ERR ||
            fit.readIdULong("AlphaDeep", alphaDeep) != NO_ERR) return;
        elevation -= heightDatum;
        revisions.fill(1);
        for (int y = 0; y < kPatchSide; ++y) for (int x = 0; x < kPatchSide; ++x) {
            const int i = y * kPatchSide + x;
            vertices[i] = {{x * kTerrainStep - kHalfMap, kHalfMap - y * kTerrainStep},
                           heights[i], 0, {0, 0, 1}, 0};
        }
        for (int y = 0; y < kPatchSide - 1; ++y) for (int x = 0; x < kPatchSide - 1; ++x) {
            const uint32_t i = y * kPatchSide + x;
            const auto& a = vertices[i];
            const auto& b = vertices[i + 1];
            const auto& c = vertices[i + kPatchSide + 1];
            const auto& d = vertices[i + kPatchSide];
            const uint32_t uv = (x ^ y) & WaterStream::kFlagBitUvModeBottomLeft;
            recipes.push_back({a.xy[0], a.xy[1], b.xy[0], b.xy[1], c.xy[0], c.xy[1], d.xy[0], d.xy[1],
                               a.elevation, b.elevation, c.elevation, d.elevation, i, uv, 0, 0});
        }
        gos_SetMapHalfExtent(kHalfMap);
        gos_SetWaterElevation(elevation);
    }

    bool draw(const glm::mat4& vp, const glm::vec3& eye, const glm::vec3& sun, float elapsed) const {
        WaterStream::VkNativeInputs inputs{};
        std::memcpy(inputs.mvp, &vp, sizeof(vp));
        inputs.waterElevation = elevation;
        inputs.mapSide = kPatchSide;
        inputs.recipeCount = static_cast<uint32_t>(recipes.size());
        gos_terrain_lighting::VkProducerSnapshot lighting{};
        lighting.numVertices = lighting.windowCount = static_cast<uint32_t>(vertices.size());
        lighting.vertices = vertices.data();
        lighting.vertexVersions = revisions.data();
        std::fill_n(lighting.lightRgb, 3, 255);
        std::fill_n(lighting.ambientRgb, 3, 55);
        std::fill_n(lighting.baseRgb, 3, 255);
        std::copy_n(&sun.x, 3, lighting.sunDir);
        std::copy_n(&eye.x, 3, lighting.camPos);
        vk_water_detail::WaterVsParams vs{};
        std::memcpy(vs.worldToClipGL, &vp, sizeof(vp));
        vs.p0[0] = elevation; vs.p0[1] = alphaDepth;
        vs.p0[2] = -kHalfMap; vs.p0[3] = kHalfMap;
        vs.p2[2] = static_cast<float>(alphaShallow >> 24);
        vs.p2[3] = static_cast<float>(alphaMiddle >> 24);
        vs.p3[0] = static_cast<float>(alphaDeep >> 24);
        vk_water_detail::WaterFsParams fs{};
        fs.f0[0] = elapsed;
        std::copy_n(&eye.x, 3, fs.f0 + 1);
        fs.f1[0] = alphaDepth; fs.f1[1] = .022f; fs.f1[2] = .92f; fs.f1[3] = 1;
        fs.f2[0] = gos_GetWaterGlintGain();
        fs.f2[1] = gos_GetWaterReflStrength();
        fs.f2[3] = -1;
        fs.f3[0] = 1280; fs.f3[1] = 720;
        const float deep[] = {.03f, .13f, .20f}, shallow[] = {.22f, .45f, .38f};
        std::copy_n(deep, 3, fs.DEEP_COLOR);
        std::copy_n(shallow, 3, fs.SHALLOW_COLOR);
        fs.f7[0] = elevation;
        fs.f8[2] = kHalfMap;
        return vk_water_detail::runPatch(1280, 720, recipes, vs, fs, inputs, lighting) != 0;
    }
};

// Only mesh construction is local: the batcher owns materials and GPU uploads. Mesh data is authored z-up and stored in render space like every stock TGL.
std::unique_ptr<TG_TypeMultiShape> makeMesh(bool plane) {
    auto mesh = std::make_unique<TG_TypeMultiShape>();
    mesh->AllocateImportedShapes(1);
    std::vector<TG_TypeVertex> vertices;
    std::vector<TG_TypeTriangle> triangles;
    const int rows = plane ? 1 : 32, cols = plane ? 1 : 64;
    constexpr float kRadius = 10.0f;
    for (int y = 0; y <= rows; ++y) for (int x = 0; x <= cols; ++x) {
        const float u = float(x) / cols, v = float(y) / rows;
        const float theta = u * 6.28318530718f, phi = v * 3.14159265359f;
        glm::vec3 n = plane ? glm::vec3(0, 0, 1) :
            glm::vec3(std::sin(phi) * std::cos(theta), std::sin(phi) * std::sin(theta), std::cos(phi));
        glm::vec3 p = plane ? glm::vec3((u - .5f) * 40, (.5f - v) * 40, 0) : n * kRadius + glm::vec3(0, 0, kRadius);
        vertices.push_back({mc2ToRender(p), mc2ToRender(n), 0xffffffffu});   // shape data lives in render space
    }
    for (int y = 0; y < rows; ++y) for (int x = 0; x < cols; ++x) {
        const uint32_t a = y * (cols + 1) + x, b = a + cols + 1;
        // Winding that faces outward in z-up space.
        const uint32_t indices[6] = {a, b, a + 1, a + 1, b, b + 1};
        for (int t = 0; t < 2; ++t) {
            TG_TypeTriangle tri{};
            float uv[6];
            for (int k = 0; k < 3; ++k) {
                const uint32_t index = indices[t * 3 + k];
                tri.Vertices[k] = index;
                uv[k * 2] = float(index % (cols + 1)) / cols;
                uv[k * 2 + 1] = float(index / (cols + 1)) / rows;
            }
            std::memcpy(&tri.uvdata, uv, sizeof(uv));
            tri.faceNormal = vertices[tri.Vertices[0]].normal;
            triangles.push_back(tri);
        }
    }
    static_cast<TG_TypeShape*>(mesh->GetTypeNode(0))->InitFromImportedMesh(
        plane ? "toy_plane" : "toy_sphere", "None", glm::vec3(0), std::move(vertices), std::move(triangles));
    const char* texture = "toy_material";
    const bool alpha = false;
    mesh->SetImportedTextures(1, &texture, &alpha);
    return mesh;
}

// A stock TGL object drawn through the static-prop batcher (the path buildings, turrets and trees take in a mission).
struct StockProp {
    const char* file;
    glm::vec3 position{};
    TG_TypeMultiShape type;
    std::unique_ptr<TG_MultiShape> shape;
    std::vector<DWORD> textures;
    bool loaded = false;

    bool load() {
        if (type.LoadBinaryCopy(file) != 0) return false;
        for (DWORD i = 0; i < type.GetNumTextures(); ++i) {
            char name[256]{};
            if (type.GetTextureName(i, name, sizeof(name)) != 0) continue;
            const auto path = (std::filesystem::path("data/tgl/128") / name).generic_string();
            const auto handle = mc2::textures::load(path.c_str(), gos_Texture_Alpha, gosHint_DontShrink);
            type.SetTextureHandle(i, handle);
            if (handle != 0xffffffffu) textures.push_back(handle);
        }
        shape.reset(type.CreateFrom());
        return loaded = shape != nullptr;
    }
    void release() {
        shape.reset();
        for (const auto handle : textures) mc2::textures::release(handle);
        textures.clear();
    }
};

float groundAt(const PatchHeights& heights, float x, float y) {
    const float fx = std::clamp((x + kHalfMap) / kTerrainStep, 0.f, float(kPatchSide - 1) - 1e-3f);
    const float fy = std::clamp((kHalfMap - y) / kTerrainStep, 0.f, float(kPatchSide - 1) - 1e-3f);
    const int ix = int(fx), iy = int(fy);
    const float tx = fx - ix, ty = fy - iy;
    const auto h = [&](int xx, int yy) { return heights[yy * kPatchSide + xx]; };
    return (h(ix, iy) * (1 - tx) + h(ix + 1, iy) * tx) * (1 - ty) + (h(ix, iy + 1) * (1 - tx) + h(ix + 1, iy + 1) * tx) * ty;
}

// Terrain base colour from height above the water line: sand, grass, dirt, rock. Stands in for the mission colormap.
std::vector<uint8_t> makeColormap(const PatchHeights& heights, float waterElevation, int side) {
    std::vector<uint8_t> rgba(size_t(side) * side * 4);
    for (int j = 0; j < side; ++j) for (int i = 0; i < side; ++i) {
        const float x = (float(i) + .5f) / side * 2 * kHalfMap - kHalfMap;
        const float y = kHalfMap - (float(j) + .5f) / side * 2 * kHalfMap;
        const float above = groundAt(heights, x, y) - waterElevation;
        const float grass[3] = {70, 104, 52}, sand[3] = {176, 160, 118}, rock[3] = {112, 106, 98};
        float c[3];
        const float s = std::clamp(above / 6.f, 0.f, 1.f), r = std::clamp((above - 30.f) / 40.f, 0.f, 1.f);
        for (int k = 0; k < 3; ++k) c[k] = (sand[k] * (1 - s) + grass[k] * s) * (1 - r) + rock[k] * r;
        const float noise = .9f + .1f * std::sin(i * 2.7f) * std::sin(j * 3.1f);
        uint8_t* px = &rgba[(size_t(j) * side + i) * 4];
        for (int k = 0; k < 3; ++k) px[k] = uint8_t(std::clamp(c[k] * noise, 0.f, 255.f));
        px[3] = 255;
    }
    return rgba;
}

// Lighting the way a mission camera publishes it, through the same producers the renderer reads.
struct Lighting {
    float dir[3]{};
    void apply(const toy_scene::LightPreset& preset) {
        mc2::lighting::LightingState state;
        state.pitch = preset.pitch; state.yaw = preset.yaw;
        mc2::lighting::sunDirFromAngles(state.pitch, state.yaw, state.sunDir);
        gos_SetTerrainLightDir(state.sunDir[0], state.sunDir[1], state.sunDir[2]);
        RenderCore::LegacyMissionLighting in;
        in.cameraDirection = {state.sunDir[0], state.sunDir[1], state.sunDir[2]};
        gos_GetTerrainLightDir(&dir[0], &dir[1], &dir[2]);
        in.effectiveDirection = {dir[0], dir[1], dir[2]};
        const float flatIntensity = std::clamp(state.sunDir[2], 0.f, 1.f);
        for (int c = 0; c < 3; ++c) {
            in.directionalColor[c] = preset.sun[c] / 255.f;
            in.ambientColor[c] = preset.ambient[c] / 255.f;
            in.flatLight[c] = std::min(1.f, (preset.sun[c] * flatIntensity + preset.ambient[c]) / 255.f);
        }
        in.sunZ = flatIntensity;
        in.authoredPitch = preset.pitch;
        in.night = preset.night;
        in.nightFactor = preset.nightFactor;
        in.daylightLevel = terrain_daylight::level(preset.pitch, preset.night, preset.nightFactor);
        visualTuning_setMissionLighting(in);
        gos_SetTerrainMissionFlatLight(in.flatLight[0], in.flatLight[1], in.flatLight[2]);
        gos_SetNightState(preset.night, preset.nightFactor);
        gos_SetTerrainDaylightLevel(in.daylightLevel);
        const float sun[3] = {float(preset.sun[0]), float(preset.sun[1]), float(preset.sun[2])};
        const float ambient[3] = {float(preset.ambient[0]), float(preset.ambient[1]), float(preset.ambient[2])};
        gos_SetPropLightContract(sun, ambient, 0, dir);
    }
};

// Minimal PNG writer: the capture hook emits a bottom-up PPM; a lane wants one openable picture.
bool writePngFromPpm(const std::string& ppm, const std::string& png) {
    std::ifstream in(ppm, std::ios::binary);
    std::string magic;
    int width = 0, height = 0, maxval = 0;
    if (!(in >> magic >> width >> height >> maxval) || magic != "P6" || width <= 0 || height <= 0) return false;
    in.get();
    std::vector<unsigned char> raw(size_t(width) * height * 3);
    in.read(reinterpret_cast<char*>(raw.data()), std::streamsize(raw.size()));
    if (size_t(in.gcount()) != raw.size()) return false;
    std::vector<unsigned char> scan;
    scan.reserve(size_t(height) * (width * 3 + 1));
    for (int y = height - 1; y >= 0; --y) {   // the dump is bottom-up
        scan.push_back(0);
        scan.insert(scan.end(), raw.begin() + size_t(y) * width * 3, raw.begin() + size_t(y + 1) * width * 3);
    }
    uLongf packedSize = compressBound(uLong(scan.size()));
    std::vector<unsigned char> packed(packedSize);
    if (compress2(packed.data(), &packedSize, scan.data(), uLong(scan.size()), 6) != Z_OK) return false;
    std::ofstream out(png, std::ios::binary);
    if (!out) return false;
    const auto put32 = [](std::vector<unsigned char>& v, uint32_t x) {
        for (int s = 24; s >= 0; s -= 8) v.push_back(uint8_t(x >> s));
    };
    const auto chunk = [&](const char* type, const std::vector<unsigned char>& data) {
        std::vector<unsigned char> body(type, type + 4);
        body.insert(body.end(), data.begin(), data.end());
        std::vector<unsigned char> head;
        put32(head, uint32_t(data.size()));
        out.write(reinterpret_cast<const char*>(head.data()), 4);
        out.write(reinterpret_cast<const char*>(body.data()), std::streamsize(body.size()));
        std::vector<unsigned char> tail;
        put32(tail, uint32_t(crc32(0, body.data(), uInt(body.size()))));
        out.write(reinterpret_cast<const char*>(tail.data()), 4);
    };
    out.write("\x89PNG\r\n\x1a\n", 8);
    std::vector<unsigned char> header;
    put32(header, uint32_t(width)); put32(header, uint32_t(height));
    header.insert(header.end(), {8, 2, 0, 0, 0});
    chunk("IHDR", header);
    chunk("IDAT", std::vector<unsigned char>(packed.begin(), packed.begin() + packedSize));
    chunk("IEND", {});
    return bool(out);
}

double msSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

struct Options {
    bool headless = false, ui = true, tune = false;
    int frames = 0, captureAt = 6;
    std::string capture, screenshot, preset = "day", camera = "low";
    std::string reload;   // shader group to recompile after the scene is up
    int reloadAt = 20;
};

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto value = [&](std::string& dst) { if (i + 1 >= argc) return false; dst = argv[++i]; return true; };
        const auto number = [&](int& dst, int lo, int hi) {
            if (i + 1 >= argc) return false;
            char* end = nullptr;
            const long v = std::strtol(argv[++i], &end, 10);
            if (*end || v < lo || v > hi) return false;
            dst = int(v);
            return true;
        };
        if (a == "--headless") o.headless = true;
        else if (a == "--frames") { if (!number(o.frames, 1, 100000)) return false; }
        else if (a == "--capture-at") { if (!number(o.captureAt, 1, 100000)) return false; }
        else if (a == "--screenshot") { if (!value(o.screenshot)) return false; }
        else if (a == "--capture") { if (!value(o.capture)) return false; }
        else if (a == "--preset") { if (!value(o.preset) || !toy_scene::findPreset(o.preset)) return false; }
        else if (a == "--camera") { toy_scene::OrbitCamera probe; if (!value(o.camera) || !toy_scene::parseCameraSpec(o.camera, probe)) return false; }
        else if (a == "--ui") o.ui = true;
        else if (a == "--no-ui") o.ui = false;
        else if (a == "--tune") o.tune = true;
        else if (a == "--reload") { if (!value(o.reload)) return false; o.tune = true; }
        else if (a == "--reload-at") { if (!number(o.reloadAt, 1, 100000)) return false; }
        else return false;
    }
    if (!o.capture.empty()) {
        o.headless = true;
        o.ui = false;
        o.screenshot = o.capture + ".ppm";
        if (!o.frames) o.frames = o.captureAt + 2;
        o.frames = std::max(o.frames, o.captureAt + 1);
    } else if (!o.screenshot.empty() && !o.frames) {
        o.captureAt = 3;
        o.frames = 12;
    }
    return !(o.headless && !o.frames);
}
}

int main(int argc, char** argv) {
    const auto start = std::chrono::steady_clock::now();
    Options options;
    if (!parseArgs(argc, argv, options)) {
        std::fprintf(stderr,
            "Usage: mc2_toy_scene [--capture out.png] [--frames N] [--capture-at N] [--preset day|dusk|night] "
            "[--camera low|cinematic|mid|high|yaw,elev,dist] [--no-ui|--ui] [--tune] [--reload Terrain|Water --reload-at N] "
            "[--headless --frames N --screenshot file.ppm]\n");
        return 2;
    }
    const bool headless = options.headless;
    const char* screenshot = options.screenshot.empty() ? nullptr : options.screenshot.c_str();
    std::optional<mc2::gate::ScopedOverride<"MC2_WINDOW_OFFSCREEN">> offscreen;
    std::optional<mc2::gate::ScopedOverride<"MC2_NO_CURSOR_GRAB">> noCursor;
    std::optional<mc2::gate::ScopedOverride<"MC2_VK_PRESENT_DUMP_PPM">> dumpPath;
    std::optional<mc2::gate::ScopedOverride<"MC2_VK_PRESENT_DUMP_FRAME">> dumpFrame;
    if (headless) {
        offscreen.emplace("1");
        noCursor.emplace("1");
    }
    const auto captureFrame = std::to_string(options.captureAt);
    if (screenshot) {
        dumpPath.emplace(screenshot);
        dumpFrame.emplace(captureFrame.c_str());
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
    Environment.screenWidth = 1280; Environment.screenHeight = 720;
    Environment.drawableWidth = 1280; Environment.drawableHeight = 720;
    auto window = graphics::create_window("MC2 Toy Scene", 1280, 720, true);
    if (!window) { SDL_Quit(); return 1; }
    initVulkanBackend(window, 1280, 720);
    gos_CreateRenderer(window, 1280, 720);
    GuiRuntime::Init();
    auto& context = mc2vk::getOrCreateEngineVulkanContext();
    auto& present = mc2vk::getOrCreateEnginePresentVk();
    if (!context.valid() || !present.valid() || !getGosPostProcess()) return 1;
    const double deviceMs = msSince(start);
    visualTuning_applyProfile("toy_scene");
    context.beginFrame();
    StockArchives archives;
    PatchHeights heights{};
    float heightDatum = 0;
    const bool stockTerrain = loadTerrainPatch(heights, heightDatum);
    PatchWater water;
    if (stockTerrain) water.load(heights, heightDatum);
    std::printf("toy_scene terrain=%s water_elevation=%.2f\n", stockTerrain ? "mc2_01" : "flat preview", water.elevation);
    mc2::textures::startSources();
    TG_TypeMultiShape atlasType;
    TG_AnimateShape atlasWalk;
    std::unique_ptr<TG_MultiShape> atlas;
    DWORD atlasTexture = 0xffffffffu;
    auto& mechBatcher = GpuMechBatcher::instance();
    if (atlasType.LoadBinaryCopy("data/tgl/atlas.tgl") == 0 &&
        atlasWalk.LoadBinaryCopy("data/tgl/atlaswalk.agl") == 0 && atlasWalk.GetNumFrames() > 0) {
        atlas.reset(atlasType.CreateFrom());
        atlasWalk.SetAnimationState(atlas.get());
        char name[256]{};
        atlasType.GetTextureName(0, name, sizeof(name));
        const auto path = (std::filesystem::path("data/tgl/128") / name).generic_string();
        atlasTexture = mc2::textures::load(path.c_str(), gos_Texture_Solid, gosHint_DontShrink);
        mechBatcher.registerVehicleType(&atlasType);
        mechBatcher.finalizeGeometry();
    }
    std::printf("toy_scene mech=%s\n", atlas ? "Atlas walk" : "unavailable");
    auto& batcher = GpuStaticPropBatcher::instance();
    // The objects are placed on land above the water line, spread around the patch centre.
    const float landLine = water.recipes.empty() ? -1e9f : water.elevation + 3.f;
    const auto place = [&](float preferredX, float preferredY) {
        for (int ring = 0; ring < 12; ++ring) for (int step = 0; step < 16; ++step) {
            const float a = step * 6.2831853f / 16.f;
            const float x = std::clamp(preferredX + ring * 40.f * std::cos(a), -kHalfMap + 60.f, kHalfMap - 60.f);
            const float y = std::clamp(preferredY + ring * 40.f * std::sin(a), -kHalfMap + 60.f, kHalfMap - 60.f);
            if (groundAt(heights, x, y) >= landLine) return glm::vec3(x, y, groundAt(heights, x, y));
        }
        return glm::vec3(preferredX, preferredY, groundAt(heights, preferredX, preferredY));
    };
    const glm::vec3 mechSpot = place(-60, 20), sphereSpot = place(10, -170);
    StockProp props[] = {{"data/tgl/pine1.tgl", place(200, 90)},
                         {"data/tgl/mediumautocannonturret.tgl", place(150, -150)},
                         {"data/tgl/d_spotlightcontrol.tgl", place(-240, -120)},
                         {"data/tgl/d_lightpost.tgl", place(-180, 180)}};
    for (auto& prop : props) std::printf("toy_scene prop=%s %s at %.0f,%.0f,%.1f\n", prop.file, prop.load() ? "loaded" : "unavailable",
                                         prop.position.x, prop.position.y, prop.position.z);
    std::printf("toy_scene mech at %.0f,%.0f,%.1f sphere at %.0f,%.0f,%.1f\n", mechSpot.x, mechSpot.y, mechSpot.z,
                sphereSpot.x, sphereSpot.y, sphereSpot.z);
    std::unique_ptr<TG_TypeMultiShape> mesh;
    std::vector<GpuStaticPropInstance> casters;
    ModelOverrideRecord material;
    material.overrideClass = "staticprop";
    material.manifestDir = ".";
    material.materials.emplace_back();
    auto& params = material.materials.front();
    params.roughness = .5f;
    bool rebuild = true, plane = false;
    char albedo[512]{}, normal[512]{}, orm[512]{};
    constexpr auto atlasAlbedo = "data/tgl/128/atlasrgb.ktx2";
    constexpr auto atlasNormal = "data/textures/mech_pbr/atlas_normal.ktx2";
    constexpr auto atlasOrm = "data/textures/mech_pbr/atlas_orm.ktx2";
    if (std::filesystem::is_regular_file(atlasNormal) && std::filesystem::is_regular_file(atlasOrm)) {
        std::snprintf(normal, sizeof(normal), "%s", atlasNormal);
        std::snprintf(orm, sizeof(orm), "%s", atlasOrm);
    }
    if (std::filesystem::is_regular_file(atlasAlbedo))
        std::snprintf(albedo, sizeof(albedo), "%s", atlasAlbedo);
    std::vector<std::string> textures;
    if (options.ui) for (const auto* root : {"data", "mods"}) {
        std::error_code error;
        std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, error), end;
        while (!error && it != end) {
            if (it->is_regular_file(error)) {
                const auto extension = it->path().extension().string();
                if (extension == ".ktx2" || extension == ".tga" || extension == ".TGA" || extension == ".KTX2")
                    textures.push_back(it->path().generic_string());
            }
            it.increment(error);
        }
    }
    std::sort(textures.begin(), textures.end());
    const auto colormap = makeColormap(heights, water.recipes.empty() ? -1e9f : water.elevation, 64);
    gos_terrain_lighting::mission_init(kPatchSide * kPatchSide, 256);
    toy_scene::OrbitCamera camera;
    toy_scene::parseCameraSpec(options.camera, camera);
    camera.target = {{0, 0, groundAt(heights, 0, 0) + 30.f}};
    const toy_scene::LightPreset* preset = toy_scene::findPreset(options.preset);
    int presetIndex = int(preset - toy_scene::kPresets);
    Lighting lighting;
    if (options.tune) tune_mode::setActive(true);
    const double assetsMs = msSince(start);
    bool running = true, ok = true;
    while (running) {
        const float elapsed = float(msSince(start) / 1000.0);
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
        }
        if (!running) break;
        if (headless && msSince(start) > 60000) { ok = false; break; }
        ++g_mc2RenderFrame;
        ++turn;
        GuiRuntime::NewFrame();
        if (options.ui) {
            ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(340, 0), ImGuiCond_FirstUseEver);
            ImGui::Begin("Toy Scene - production material");
            rebuild |= ImGui::Checkbox("Plane preset", &plane);
            for (int p = 0; p < int(std::size(toy_scene::kPresets)); ++p) {
                if (p) ImGui::SameLine();
                if (ImGui::RadioButton(toy_scene::kPresets[p].name, &presetIndex, p)) preset = &toy_scene::kPresets[p];
            }
            for (const auto& bookmark : toy_scene::kBookmarks) {
                if (ImGui::Button(bookmark.name)) toy_scene::parseCameraSpec(bookmark.name, camera);
                ImGui::SameLine();
            }
            ImGui::NewLine();
            ImGui::SliderAngle("Orbit yaw", &camera.yaw);
            ImGui::SliderFloat("Elevation", &camera.elevation, 1, 89.9f);
            ImGui::SliderFloat("Distance", &camera.distance, 60, 1500);
            auto picker = [&](const char* label, char* path) {
                if (ImGui::BeginCombo(label, *path ? path : "Unassigned")) {
                    if (ImGui::Selectable("Unassigned", !*path)) { *path = 0; rebuild = true; }
                    for (const auto& file : textures) if (ImGui::Selectable(file.c_str(), file == path)) {
                        std::snprintf(path, 512, "%s", file.c_str()); rebuild = true;
                    }
                    ImGui::EndCombo();
                }
                ImGui::PushID(label);
                ImGui::InputText("File", path, 512);
                ImGui::PopID();
            };
            picker("Albedo (stock / mods)", albedo);
            picker("Normal (stock / mods)", normal);
            picker("ORM (stock / mods)", orm);
            rebuild |= ImGui::SliderFloat("Roughness", &params.roughness, 0, 1);
            rebuild |= ImGui::SliderFloat("Metallic", &params.metallic, 0, 1);
            rebuild |= ImGui::SliderFloat("Normal strength", &params.normalStrength, 0, 2);
            rebuild |= ImGui::SliderFloat("AO strength", &params.aoStrength, 0, 1);
            rebuild |= ImGui::SliderFloat2("UV scale", params.uvScale, .1f, 10);
            rebuild |= ImGui::Button("Apply texture set");
            if (ImGui::Button("Shader tuning")) tune_mode::setActive(!tune_mode::active());
            ImGui::TextUnformatted(stockTerrain ? "Terrain: mc2_01" : "Terrain: flat preview");
            ImGui::TextUnformatted(atlas ? "Mech: Atlas walk" : "Mech: unavailable");
            ImGui::TextUnformatted(water.recipes.empty() ? "Water: unavailable" : "Water: mc2_01 shoreline");
            ImGui::End();
        }
        if (!options.reload.empty() && g_mc2RenderFrame == static_cast<uint32_t>(options.reloadAt))
            std::printf("toy_scene reload group=%s requested=%d\n", options.reload.c_str(), TuneMode::requestReload(options.reload.c_str()) ? 1 : 0);
        if (!options.reload.empty() && g_mc2RenderFrame > static_cast<uint32_t>(options.reloadAt) && g_mc2RenderFrame % 30 == 0)
            std::printf("toy_scene reload status=%s swap=%s\n", TuneMode::reloadStatus().c_str(), mc2vk::infra::moduleReloadStatus().c_str());
        if (rebuild) {
            context.waitIdle("toy material update");
            batcher.onMapUnload();
            mesh = makeMesh(plane);
            params.albedoPath = albedo; params.normalPath = normal; params.ormPath = orm;
            batcher.registerMultiShape(mesh.get(), true, &material);
            for (auto& prop : props) if (prop.loaded) batcher.registerMultiShape(&prop.type, false, nullptr, true);
            batcher.finalizeGeometry();
            casters.assign(1, {});
            auto& preview = casters.front();
            for (int i = 0; i < 4; ++i) preview.modelMatrix[i * 5] = 1;
            const glm::vec3 sphereRender = mc2ToRender(sphereSpot + glm::vec3(0, 0, plane ? 1.f : 0.f));
            preview.modelMatrix[3] = sphereRender.x; preview.modelMatrix[7] = sphereRender.y; preview.modelMatrix[11] = sphereRender.z;
            preview.actorTint = mc2::prop_light::kNeutral | 0xffffu;
            for (auto& prop : props) {
                if (!prop.loaded) continue;
                glm::vec3 position = mc2ToRender(prop.position);
                glm::quat rotation(1, 0, 0, 0);
                prop.shape->TransformMultiShape_HierarchyOnly(&position, &rotation);
                for (int i = 0; i < prop.shape->GetNumShapes(); ++i) {
                    const auto* leaf = prop.shape->GetShapeRec(i);
                    GpuStaticPropInstance instance{};
                    if (leaf->node && prop.type.GetTypeNode(i)->GetNodeType() == SHAPE_NODE &&
                        batcher.buildRecipeFromShape(leaf->node.get(), leaf->shapeToWorld, 0, 0, 0, &instance))
                        casters.push_back(instance);
                }
            }
            rebuild = false;
        }
        const auto view = camera.view();
        glm::vec3 eye, target, up;
        mc2ToRender(eye, glm::vec3(view.eye[0], view.eye[1], view.eye[2]));
        mc2ToRender(target, glm::vec3(camera.target[0], camera.target[1], camera.target[2]));
        mc2ToRender(up, glm::vec3(view.up[0], view.up[1], view.up[2]));
        const auto projection = glm::perspectiveRH_ZO(glm::radians(45.0f), 1280.f / 720.f, 5000.f, 1.f);
        const auto vp = projection * glm::lookAtRH(eye, target, up);
        // worldToClipGL consumes MC2 (z-up) world positions in every pass; shapes carry render-space transforms and the shaders convert.
        const glm::mat4 mc2ToRenderMatrix(glm::vec4(-1, 0, 0, 0), glm::vec4(0, 0, 1, 0), glm::vec4(0, 1, 0, 0), glm::vec4(0, 0, 0, 1));
        const glm::mat4 vpMc2 = vp * mc2ToRenderMatrix;
        const auto vpRows = glm::transpose(vpMc2);
        lighting.apply(*preset);
        const glm::vec3 lightDir(lighting.dir[0], lighting.dir[1], lighting.dir[2]);
        gos_SetWorldToClipGL(glm::transpose(vpMc2));
        gos_SetTerrainCameraPos(view.eye[0], view.eye[1], view.eye[2]);
        if (auto* packets = RenderCore::framePackets().begin(g_mc2RenderFrame)) {
            RenderCore::ViewPacket packet;
            packet.id = RenderCore::kMainSceneViewId;
            packet.frame = g_mc2RenderFrame;
            packet.viewport[2] = 1280;
            packet.viewport[3] = 720;
            std::memcpy(packet.uniforms.worldToClipGL, &vpMc2, sizeof(vpMc2));
            packet.uniforms.cameraWorldPos[0] = view.eye[0];
            packet.uniforms.cameraWorldPos[1] = view.eye[1];
            packet.uniforms.cameraWorldPos[2] = view.eye[2];
            packets->addView(packet);
            RenderCore::framePackets().publish();
        }
        // Local lights (night lamp and searchlight) join the shared terrain/object light pool, as a mission's lamps do.
        gos_terrain_lighting::BeginFrame();
        if (preset->night) {
            const auto& lamp = props[3], & searchlight = props[2];
            gos_terrain_lighting::GpuTerrainLight pool{};
            const glm::vec3 lampAt = mc2ToRender(lamp.position + glm::vec3(0, 0, 22.f));
            pool.position[0] = lampAt.x; pool.position[1] = lampAt.y; pool.position[2] = lampAt.z;
            pool.lightType = 3u;
            pool.color[0] = 1.f; pool.color[1] = .82f; pool.color[2] = .55f;
            pool.closeDistance = 0; pool.farDistance = 120; pool.oneOverDistance = 1.f / 120.f; pool.intensity = 1.6f;
            gos_terrain_lighting::QueueBeaconLight(pool);
            const glm::vec3 searchAt = mc2ToRender(searchlight.position + glm::vec3(0, 0, 30.f));
            pool.position[0] = searchAt.x; pool.position[1] = searchAt.y; pool.position[2] = searchAt.z;
            const glm::vec3 aim = mc2ToRender(glm::normalize(glm::vec3(.8f, .35f, -.5f)));
            pool.lightType = gos_terrain_lighting::PackPoolLightType(2u, aim.x, aim.y, aim.z, .9f, 0u);
            pool.color[0] = .85f; pool.color[1] = .92f; pool.color[2] = 1.f;
            pool.farDistance = 260; pool.oneOverDistance = 1.f / 260.f; pool.intensity = 2.4f;
            gos_terrain_lighting::QueueBeaconLight(pool);
        }
        gos_terrain_lighting::PackAndDispatch();
        for (const auto& instance : casters) batcher.submitCachedInstance(instance);
        bool mechSubmitted = false;
        if (atlas) {
            const auto frame = static_cast<long>(elapsed * atlasWalk.GetFrameRate()) % atlasWalk.GetNumFrames();
            atlas->SetFrameNum(static_cast<float>(frame));
            glm::vec3 position = mc2ToRender(mechSpot);
            glm::quat rotation(1, 0, 0, 0);
            atlas->TransformMultiShape_HierarchyOnly(&position, &rotation);
            GpuMechSubmitDesc mech{};
            mech.mechShape = atlas.get();
            mech.slot0TexHandle = atlasTexture;
            mechSubmitted = mechBatcher.submitActor(mech);
            mechBatcher.flush();
        }
        auto* post = getGosPostProcess();
        post->setMapHalfExtent(kHalfMap);   // the patch is the map: fog and out-of-bounds shading key off its edge
        post->beginScene();
        mc2_vk_shadow_island_run_movers(&vpRows[0][0], &lightDir.x, casters.data(),
                                       static_cast<unsigned int>(casters.size()));
        mc2_vk_shadow_island_submit_frame();
        const Mc2TerrainTier1Patch patch{0, 0, kPatchSide - 1, kPatchSide - 1, 1};
        Mc2TerrainTier1Feed terrain{};
        mc2_terrain_tier1_fill_shared_params(&terrain, nullptr);   // lighting, tints, shadows, light pool: the game's producers
        terrain.patches = &patch; terrain.patchCount = 1;
        terrain.mapSide = kPatchSide; terrain.halfMap = kHalfMap;
        terrain.heightCpu = heights.data(); terrain.heightBytes = sizeof(heights); terrain.heightVersion = 1;
        terrain.colormapBytes = colormap.data(); terrain.colormapByteCount = colormap.size();
        terrain.colormapWidth = terrain.colormapHeight = 64; terrain.colormapVkFormat = 37; terrain.colormapVersion = 1;
        terrain.atlasTopLeftX = -kHalfMap; terrain.atlasTopLeftY = kHalfMap;
        terrain.atlasOneOverWorldUnits = .5f / terrain.halfMap;
        std::memcpy(terrain.worldToClipGL, &vpMc2, sizeof(terrain.worldToClipGL));
        if (!mc2_vk_terrain_island_run_feed(1280, 720, &terrain)) { ok = false; break; }
        post->markTerrainDrawn();
        if (!mc2_vk_color_prop_island_run(1280, 720)) { ok = false; break; }
        if (mechSubmitted && !mc2_vk_mech_island_run(1280, 720)) { ok = false; break; }
        if (!water.recipes.empty() && !water.draw(vpMc2, glm::vec3(view.eye[0], view.eye[1], view.eye[2]), lightDir, elapsed)) {
            std::fprintf(stderr, "toy_scene water pass failed\n");
            ok = false;
            break;
        }
        mc2_color_prop_island_end_frame();
        post->endScene();
        GuiRuntime::Render();
        present.setCaptureFrame(g_mc2RenderFrame, 0);
        if (!present.presentFrame(1280, 720, screenshot != nullptr)) { ok = false; break; }
        if (g_mc2RenderFrame == 1) {
            std::printf("toy_scene startup_scene_ms=%.3f scene_ready=true device_ms=%.0f assets_ms=%.0f\n", msSince(start), deviceMs, assetsMs);
            std::fflush(stdout);
        }
        if (options.frames && g_mc2RenderFrame >= static_cast<uint32_t>(options.frames)) running = false;
    }
    context.waitIdle("toy shutdown");
    batcher.onMapUnload();
    mechBatcher.onMapUnload();
    atlas.reset();
    for (auto& prop : props) prop.release();
    if (atlasTexture != 0xffffffffu) mc2::textures::release(atlasTexture);
    mesh.reset();
    gos_terrain_lighting::mission_shutdown();
    GuiRuntime::Shutdown();
    gos_DestroyRenderer();
    gos::host::shutdownVulkanBackend();
    graphics::destroy_window(window);
    SDL_Quit();
    bool wrote = !screenshot || std::filesystem::exists(screenshot);
    if (wrote && !options.capture.empty()) {
        wrote = writePngFromPpm(options.screenshot, options.capture);
        std::error_code ignored;
        std::filesystem::remove(options.screenshot, ignored);
        std::printf("toy_scene capture=%s %s preset=%s camera=%s\n", options.capture.c_str(), wrote ? "written" : "FAILED",
                    options.preset.c_str(), options.camera.c_str());
    }
    return ok && wrote ? 0 : 1;
}
