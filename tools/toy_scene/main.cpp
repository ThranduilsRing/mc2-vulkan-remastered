#include "ToySceneHost.h"
#include "Gates/gate_cold.h"
#include "Gates/render_options_publish.h"
#include "gameos.hpp"
#include "diagnostic_trace.h"
#include "gos_render.h"
#include "gos_host_vk.h"
#include "gos_postprocess.h"
#include "gos_mech_batcher.h"
#include "gos_smoke.h"
#include "gos_static_prop_batcher.h"
#include "gos_static_prop_registry.h"
#include "GameAdapters/StaticPropRenderAdapter.h"
#include "mclib/prop_light_contract.h"
#include "vulkan_context.h"
#include "engine_present_vk.h"
#include "tune_mode_state.h"
#include "vulkan_terrain_island.h"
#include "vulkan_color_prop_island.h"
#include "vulkan_mech_island.h"
#include "vulkan_shadow_island_live.h"
#include "static_caster_set.h"
#include "gos_terrain_lod_chunk.h"
#include "vulkan_water_island.h"
#include "visual_tuning_profile.h"
#include "mclib/msl.h"
#ifndef ENABLE_ASSIMP_IMPORTER
#define ENABLE_ASSIMP_IMPORTER 1
#endif
#include "mclib/assimp_importer.h"
#include "mclib/fastfile.h"
#include "mclib/packet.h"
#include "mclib/inifile.h"
#include "mclib/vertex.h"
#include "mclib/texture_assets.h"
#include "RenderCore/FramePackets.h"
#include "RenderCore/EngineView.h"
#include "GuiRuntime/GraphicsOptionsWindow_internal.h"
#include "GuiRuntime/GuiRuntime.h"
#include "GuiRuntime/TuneMode.h"
#include "gos_terrain_lighting.h"
#include "terrain_field_store.h"
#include "terrain_deform_stamp.h"
#include "gos_terrain_lod_chunk_internal.h"
#include "vk_render_infra.h"
#include "utils/terrain_daylight.h"
#include "utils/colour_grade.h"
#include "mclib/lighting_state.h"
#include "mclib/camera.h"
#include "mclib/mover_lamps.h"
#include "mclib/cone_glow.h"
#include "code/render_view.h"
#include "mclib/spotlight_diag.h"
#include "mclib/terrain_normal_load.h"
#include "mclib/terrain.h"
#include "mclib/vk_scene_renderer.h"
#include "mclib/render_submissions.h"
#include "toy_fx.h"
#include <glm/gtc/type_ptr.hpp>
#include <span>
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
// misc.fst carries data/objects/effects.csv and compbas.csv: stock installs ship no loose copy, and a loose one would change the sim data fingerprint.
struct StockArchives {
    StockArchives() {
        maxFastFiles = 4;
        fastFiles = static_cast<FastFile**>(std::calloc(maxFastFiles, sizeof(*fastFiles)));
        if (fastFiles) {
            for (const auto* path : {"mission.fst", "tgl.fst", "textures.fst", "misc.fst"})
                if (std::filesystem::is_regular_file(path)) FastFileInit(path);
        }
    }
    ~StockArchives() { FastFileFini(); }
};

constexpr int kMaxSide = 129;   // storage bound; the live patch is gSide x gSide vertices of gStep world units
int gW = 1280, gH = 720;   // render size (--res WxH); the cost harness runs at 1920x1080 and 3840x2160
float gHfov = 65.f;       // horizontal field of view in degrees (the game camera default, Wide preset; its vertical follows the aspect)
int gSide = 9;
float gStep = 128.f;
float gHalf = (9 - 1) * 128.f * .5f;
using PatchHeights = std::array<float, kMaxSide * kMaxSide>;
int gCropMax = 512;   // largest burn-in crop side in texels (--crop N)
int gCenterX = 72, gCenterY = 33;   // the mission vertex the patch is centred on (--center X,Y); the default is the shoreline spot
int gMapSide = 0, gFirstX = 0, gFirstY = 0;   // the mission map's vertex side and the patch's first vertex
bool loadTerrainPatch(PatchHeights& heights, float& heightDatum) {
    PacketFile mission;
    if (mission.open("data/missions/mc2_01.pak") != NO_ERR || mission.seekPacket(0) != NO_ERR)
        return false;
    const int bytes = mission.getPacketSize();
    if (bytes <= 0 || bytes % sizeof(PostcompVertex) != 0) return false;
    const int count = bytes / sizeof(PostcompVertex);
    const int side = static_cast<int>(std::sqrt(count));
    const int centerX = gCenterX, centerY = gCenterY;
    if (centerX < gSide / 2 || centerY < gSide / 2 || side <= centerY + gSide / 2 || side <= centerX + gSide / 2 || side > 2048 || side * side != count) return false;
    std::vector<PostcompVertex> vertices(count);
    if (mission.readPacket(0, reinterpret_cast<unsigned char*>(vertices.data())) != bytes) return false;
    const int firstX = centerX - gSide / 2, firstY = centerY - gSide / 2;
    gMapSide = side; gFirstX = firstX; gFirstY = firstY;
    heightDatum = vertices[centerY * side + centerX].elevation;
    for (int y = 0; y < gSide; ++y)
        for (int x = 0; x < gSide; ++x)
            heights[y * gSide + x] = vertices[(firstY + y) * side + firstX + x].elevation - heightDatum;
    return true;
}

struct PatchWater {
    std::vector<WaterStream::WaterRecipe> recipes;
    std::array<gos_terrain_lighting::GpuTerrainVertexInput, kMaxSide * kMaxSide> vertices{};
    std::array<uint64_t, kMaxSide * kMaxSide> revisions{};
    float elevation = 0, alphaDepth = 1;
    DWORD alphaShallow = 0, alphaMiddle = 0, alphaDeep = 0;

    // The water of the mission shoreline patch: the real mission water block.
    void load(const PatchHeights& heights, float heightDatum) {
        FitIniFile fit;
        if (fit.open("data/missions/mc2_01.fit") != NO_ERR || fit.seekBlock("Water") != NO_ERR ||
            fit.readIdFloat("Elevation", elevation) != NO_ERR || fit.readIdFloat("AlphaDepth", alphaDepth) != NO_ERR ||
            fit.readIdULong("AlphaShallow", alphaShallow) != NO_ERR ||
            fit.readIdULong("AlphaMiddle", alphaMiddle) != NO_ERR ||
            fit.readIdULong("AlphaDeep", alphaDeep) != NO_ERR) return;
        elevation -= heightDatum;
        build(heights);
    }
    // A synthetic scene sets the same fields by hand (mc2_01 values for the alpha bands) and shares the build.
    void loadSynthetic(const PatchHeights& heights, float waterElevation) {
        alphaDepth = 36.f;
        alphaShallow = 0x40000000u; alphaMiddle = 0x90000000u; alphaDeep = 0xf0000000u;
        FitIniFile fit;   // the alpha bands of the stock shoreline mission when its data is installed
        float ignored = 0;
        if (fit.open("data/missions/mc2_01.fit") == NO_ERR && fit.seekBlock("Water") == NO_ERR &&
            fit.readIdFloat("Elevation", ignored) == NO_ERR) {
            fit.readIdFloat("AlphaDepth", alphaDepth); fit.readIdULong("AlphaShallow", alphaShallow);
            fit.readIdULong("AlphaMiddle", alphaMiddle); fit.readIdULong("AlphaDeep", alphaDeep);
        }
        elevation = waterElevation;
        build(heights);
    }
    void build(const PatchHeights& heights) {
        revisions.fill(1);
        for (int y = 0; y < gSide; ++y) for (int x = 0; x < gSide; ++x) {
            const int i = y * gSide + x;
            vertices[i] = {{x * gStep - gHalf, gHalf - y * gStep},
                           heights[i], 0, {0, 0, 1}, 0};
        }
        for (int y = 0; y < gSide - 1; ++y) for (int x = 0; x < gSide - 1; ++x) {
            const uint32_t i = y * gSide + x;
            const auto& a = vertices[i];
            const auto& b = vertices[i + 1];
            const auto& c = vertices[i + gSide + 1];
            const auto& d = vertices[i + gSide];
            const uint32_t uv = (x ^ y) & WaterStream::kFlagBitUvModeBottomLeft;
            recipes.push_back({a.xy[0], a.xy[1], b.xy[0], b.xy[1], c.xy[0], c.xy[1], d.xy[0], d.xy[1],
                               a.elevation, b.elevation, c.elevation, d.elevation, i, uv, 0, 0});
        }
        gos_SetMapHalfExtent(gHalf);
        gos_SetWaterElevation(elevation);
    }

    bool draw(const glm::mat4& vp, const glm::vec3& eye, const glm::vec3& sun, float elapsed) const {
        WaterStream::VkNativeInputs inputs{};
        std::memcpy(inputs.mvp, &vp, sizeof(vp));
        inputs.waterElevation = elevation;
        inputs.mapSide = gSide;
        inputs.recipeCount = static_cast<uint32_t>(recipes.size());
        gos_terrain_lighting::VkProducerSnapshot lighting{};
        lighting.numVertices = lighting.windowCount = static_cast<uint32_t>(gSide * gSide);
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
        vs.p0[2] = -gHalf; vs.p0[3] = gHalf;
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
        fs.f3[0] = float(gW); fs.f3[1] = float(gH);
        const float deep[] = {.03f, .13f, .20f}, shallow[] = {.22f, .45f, .38f};
        std::copy_n(deep, 3, fs.DEEP_COLOR);
        std::copy_n(shallow, 3, fs.SHALLOW_COLOR);
        fs.f7[0] = elevation;
        fs.f8[2] = gHalf;
        return vk_water_detail::runPatch(gW, gH, recipes, vs, fs, inputs, lighting) != 0;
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
        const std::string_view fileName(file);
        if (fileName.size() > 4 && fileName.substr(fileName.size() - 4) == ".glb") {   // a glb prop (lane L NVIDIA-tree comparison): the game's own override import
            if (ImportGeometryFromFile(file, &type, false, false, true) != 0) return false;
        } else
        if (type.LoadBinaryCopy(file) != 0) return false;
        for (DWORD i = 0; i < type.GetNumTextures(); ++i) {
            char name[256]{};
            if (type.GetTextureName(i, name, sizeof(name)) != 0) continue;
            const auto path = (std::filesystem::path("data/tgl/128") / name).generic_string();
            // As a mission loads a tree/building (bdactor_tree.cpp): an "a_" texture is alpha-cutout, and the TYPE records it
            // (SetTextureAlpha), which is what puts the type in the alpha-ON class and makes its RT rows cutout.
            const bool alpha = S_strnicmp(name, "a_", 2) == 0;
            const auto handle = mc2::textures::load(path.c_str(), alpha ? gos_Texture_Alpha : gos_Texture_Solid, gosHint_DisableMipmap | gosHint_DontShrink);
            type.SetTextureHandle(i, handle);
            if (handle != 0xffffffffu) { textures.push_back(handle); type.SetTextureAlpha(i, alpha); }
        }
        if (const char* ll = std::getenv("MC2_TOY_LEAFLIGHT")) {   // lane L lab: baked leaf light per vertex (file: per piece a uint32 count then that many uint32 vertex-colour words)
            if (FILE* lf = std::fopen(ll, "rb")) { int appliedLL = 0;
                for (int i = 0; i < type.GetNumShapes(); ++i) {
                    auto* ts = dynamic_cast<TG_TypeShape*>(type.GetTypeNode(i));
                    if (!ts || ts->GetNumTypeVertices() <= 0) continue;
                    uint32_t n = 0; if (std::fread(&n, 4, 1, lf) != 1 || int(n) != ts->GetNumTypeVertices()) break;
                    for (uint32_t v = 0; v < n; ++v) { uint32_t w = 0; if (std::fread(&w, 4, 1, lf) != 1) break; ts->GetTypeVerticesMutable()[v].aRGBLight = w; ++appliedLL; }
                }
                std::fclose(lf);
                std::printf("[LEAFLIGHT] applied %d verts shapes=%d\n", appliedLL, int(type.GetNumShapes()));
            }
        }
        if (fileName.size() > 4 && fileName.substr(fileName.size() - 4) == ".glb") type.SetAlphaTest(true);   // as bdactor_type.cpp does for every tree shape: the leaf flag (crown normals, crown light) in the static-prop batcher keys off it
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
    const float fx = std::clamp((x + gHalf) / gStep, 0.f, float(gSide - 1) - 1e-3f);
    const float fy = std::clamp((gHalf - y) / gStep, 0.f, float(gSide - 1) - 1e-3f);
    const int ix = int(fx), iy = int(fy);
    const float tx = fx - ix, ty = fy - iy;
    const auto h = [&](int xx, int yy) { return heights[yy * gSide + xx]; };
    return (h(ix, iy) * (1 - tx) + h(ix + 1, iy) * tx) * (1 - ty) + (h(ix, iy + 1) * (1 - tx) + h(ix + 1, iy + 1) * tx) * ty;
}

// The mission's own burn-in colormap (the stock mc2_01.burnin.jpg, read through the same decoder and file system as a mission load),
// cropped to the patch at native resolution (at most 512 texels a side). Empty when the file is absent: the caller keeps the synthetic map.
extern "C" unsigned char* BurninJpeg_DecodeRGB(const unsigned char* data, int dataLen, int* outW, int* outH);
extern "C" void BurninJpeg_FreePixels(unsigned char* px);
std::vector<uint8_t> loadBurninCrop(int& side) {
    side = 0;
    if (gMapSide <= 0) return {};
    // The install ships the colormap as the 5120 x 5120 .burnin.tga (a mission reads the .jpg sidecar first, then the .tga), so the toy
    // tries both: without it the toy ground is a 64-texel synthetic map and nothing about the terrain look matches the game.
    File file;
    bool tga = false;
    if (file.open("data/textures/mc2_01.burnin.jpg") != NO_ERR) {
        if (file.open("data/textures/mc2_01.burnin.tga") != NO_ERR) return {};
        tga = true;
    }
    const long size = file.fileSize();
    if (size <= 0 || size > 256L * 1024 * 1024) return {};
    std::vector<unsigned char> bytes(size);
    if (file.read(bytes.data(), size) != size) return {};
    file.close();
    int w = 0, h = 0;
    unsigned char* rgb = nullptr;
    std::vector<unsigned char> tgaRgb;
    if (tga) {   // uncompressed true-colour TGA (type 2), 24 or 32 bit, BGR(A); bottom-up unless descriptor bit 5 is set
        if (size < 18 || bytes[2] != 2) return {};
        w = bytes[12] | (bytes[13] << 8); h = bytes[14] | (bytes[15] << 8);
        const int depth = bytes[16], bpp = depth / 8, idLen = bytes[0];
        const bool topDown = (bytes[17] & 0x20) != 0;
        if (w <= 0 || w != h || (depth != 24 && depth != 32) || int64_t(size) < 18 + idLen + int64_t(w) * h * bpp) return {};
        tgaRgb.resize(size_t(w) * h * 3);
        const unsigned char* src = bytes.data() + 18 + idLen;
        for (int y = 0; y < h; ++y) {
            const unsigned char* row = src + size_t(topDown ? y : h - 1 - y) * w * bpp;
            unsigned char* dst = &tgaRgb[size_t(y) * w * 3];
            for (int x = 0; x < w; ++x) { dst[x * 3] = row[x * bpp + 2]; dst[x * 3 + 1] = row[x * bpp + 1]; dst[x * 3 + 2] = row[x * bpp]; }
        }
        rgb = tgaRgb.data();
    } else rgb = BurninJpeg_DecodeRGB(bytes.data(), int(size), &w, &h);
    if (!rgb || w <= 0 || w != h) { if (rgb && !tga) BurninJpeg_FreePixels(rgb); return {}; }
    // Texel of vertex (i, j): the colormap spans the map's vertices, north at the top (the mission's own mapping).
    // The engine's atlas spans side*worldUnitsPerVertex from -half (u = (x+half)/span); vertex i sits at (i-half)*step, so u = i/side.
    const double perVertex = double(w) / gMapSide;
    const int x0 = int(std::lround(gFirstX * perVertex)), y0 = int(std::lround(gFirstY * perVertex));
    const int span = int(std::lround((gSide - 1) * perVertex));
    std::printf("toy_scene burnin_crop w=%d x0=%d y0=%d span=%d\n", w, x0, y0, span);
    side = std::min(gCropMax, span);
    std::vector<uint8_t> rgba(size_t(side) * side * 4);
    for (int j = 0; j < side; ++j) for (int i = 0; i < side; ++i) {
        const int sx = std::clamp(x0 + int((i + .5) * span / side), 0, w - 1), sy = std::clamp(y0 + int((j + .5) * span / side), 0, h - 1);
        const unsigned char* src = rgb + (size_t(sy) * w + sx) * 3;
        uint8_t* px = &rgba[(size_t(j) * side + i) * 4];
        px[0] = src[0]; px[1] = src[1]; px[2] = src[2]; px[3] = 255;
    }
    if (!tga) BurninJpeg_FreePixels(rgb);
    return rgba;
}

// Terrain base colour from height above the water line: sand, grass, dirt, rock. Stands in for the mission colormap.
std::vector<uint8_t> makeColormap(const PatchHeights& heights, float waterElevation, int side) {
    std::vector<uint8_t> rgba(size_t(side) * side * 4);
    for (int j = 0; j < side; ++j) for (int i = 0; i < side; ++i) {
        const float x = (float(i) + .5f) / side * 2 * gHalf - gHalf;
        const float y = gHalf - (float(j) + .5f) / side * 2 * gHalf;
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
        if (preset.explicitDir) for (int c = 0; c < 3; ++c) state.sunDir[c] = preset.dir[c];
        {   // the shader and the shadow pass expect a unit direction
            const float len = std::sqrt(state.sunDir[0] * state.sunDir[0] + state.sunDir[1] * state.sunDir[1] + state.sunDir[2] * state.sunDir[2]);
            if (len > 1e-6f) for (float& c : state.sunDir) c /= len;
        }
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
        if (preset.explicitDir) for (int c = 0; c < 3; ++c) in.flatLight[c] = preset.flat[c];
        in.sunZ = flatIntensity;
        in.authoredPitch = preset.pitch;
        in.night = preset.night;
        in.nightFactor = preset.nightFactor;
        in.daylightLevel = terrain_daylight::level(preset.pitch, preset.night, preset.nightFactor);
        visualTuning_setMissionLighting(in);
        gos_SetTerrainMissionFlatLight(in.flatLight[0], in.flatLight[1], in.flatLight[2]);
        gos_SetNightState(preset.night, preset.nightFactor);
        gos_SetTerrainDaylightLevel(in.daylightLevel);
        // a lighting preset is a mission load here: the game's latch, so the toy shows the shipped Day colours (none for a night preset)
        colour_grade::capturePreset(mc2::options::current().colourGrade, preset.pitch, preset.night, preset.nightFactor);
        const float sun[3] = {float(preset.sun[0]), float(preset.sun[1]), float(preset.sun[2])};
        const float ambient[3] = {float(preset.ambient[0]), float(preset.ambient[1]), float(preset.ambient[2])};
        gos_SetPropLightContract(sun, ambient, 0, dir);
    }
};

// The camera a mission owns, reduced to what the shared lighting producers read: the sun/ambient members, night state, the world-light
// pool (slot-indexed; the light-pool packer reads the same array) and the position the local shadow tiles are chosen around.
struct ToyCamera : Camera {
    void setup() {
        worldLights = static_cast<TG_LightPtr*>(std::calloc(MAX_LIGHTS_IN_WORLD, sizeof(TG_LightPtr)));
        activeLights = static_cast<TG_LightPtr*>(std::calloc(MAX_LIGHTS_IN_WORLD, sizeof(TG_LightPtr)));
        terrainLights = static_cast<TG_LightPtr*>(std::calloc(MAX_LIGHTS_IN_WORLD, sizeof(TG_LightPtr)));
        numLights = MAX_LIGHTS_IN_WORLD; numActiveLights = MAX_LIGHTS_IN_WORLD; numTerrainLights = 0;
    }
    void orbit(float w, float h, float fov, float yawRad, float elev, float dist, const float t[3]) {
        screenResolution = glm::vec3(w, h, 0.f);
        gos_GetViewport(&viewMulX, &viewMulY, &viewAddX, &viewAddY);
        usePerspective = true; camera_fov = fov;
        cameraRotation = yawRad * 57.29577951f; projectionAngle = elev; cameraAltitude = dist;
        position = glm::vec3(t[0], t[1], t[2]);
        cameraShift.x = t[0]; cameraShift.y = t[1]; cameraShiftZ = t[2];
        calculateProjectionConstants();
    }
    const glm::mat4& originM() const { return cameraOrigin; }
    const glm::mat4& toClipM() const { return cameraToClip; }
    const glm::mat4& worldToClipM() const { return worldToClip; }
    void publish(const toy_scene::LightPreset& p, const glm::vec3& focusMc2, const glm::vec3& eyeMc2) {
        isNight = p.night; nightFactor = p.nightFactor;
        lightPitch = p.pitch; lightYaw = p.yaw;
        float d[3];
        mc2::lighting::sunDirFromAngles(p.pitch, p.yaw, d);
        if (p.explicitDir) for (int c = 0; c < 3; ++c) d[c] = p.dir[c];
        lightDirection = glm::vec3(d[0], d[1], d[2]);
        lightRed = p.sun[0]; lightGreen = p.sun[1]; lightBlue = p.sun[2];
        ambientRed = p.ambient[0]; ambientGreen = p.ambient[1]; ambientBlue = p.ambient[2];
        bakeSnapshot = lightMembers();
        position = focusMc2;
        physicalPos = eyeMc2;
        for (long i = 0; i < MAX_LIGHTS_IN_WORLD; ++i) activeLights[i] = worldLights[i];   // slot-aligned, as the packer indexes it
    }
};

glm::vec3 nodePositionMc2(TG_MultiShape* shape, long nodeId) {
    const TG_ShapeRec* rec = shape->GetShapeRec(int(nodeId));
    if (!rec) return glm::vec3(0);
    const float* m = glm::value_ptr(rec->shapeToWorld);   // render space; MC2 = (-x, z, y)
    return glm::vec3(-m[3], m[11], m[7]);
}

// The lamps of a scene object, registered and updated the way the mission's building and mech appearances do it: one world light
// per authored beam of every SpotLight_ leaf, aimed from the leaf's live pose each frame, plus the leaf's cone glow.
struct LampSource {
    TG_MultiShape* shape = nullptr;
    bool mover = false;
    std::string label;
    std::vector<long> nodeIds;
    std::vector<TG_LightPtr> lights;
    std::vector<DWORD> slots;
    bool manual = false;               // the model has no SpotLight_ leaf: one authored beam of the scene instead
    mc2_cone_glow::NodeBeam manualBeam{};
};
struct LampRig {
    std::vector<LampSource> sources;
    static TG_LightPtr makeBuildingLight() {
        TG_LightPtr light = static_cast<TG_LightPtr>(std::malloc(sizeof(TG_Light)));
        light->init(TG_LIGHT_POINT);
        light->SetaRGB(0xffe8c870);
        light->SetIntensity(0.5f);
        light->SetFalloffDistances(20.0f, 80.0f);
        return light;
    }
    void add(TG_MultiShape* shape, bool mover, const char* label, const mc2_cone_glow::NodeBeam* fallback) {
        if (!shape) return;
        LampSource src;
        src.shape = shape; src.mover = mover; src.label = label;
        int leaves = 0;
        for (int i = 0; i < shape->GetNumShapes(); ++i) {
            const TG_ShapeRec* rec = shape->GetShapeRec(i);
            if (!rec || !rec->node || !rec->node->GetIsSpotlight()) continue;
            const char* name = rec->node->getNodeName();
            if (!name) continue;
            const long nodeId = shape->GetNodeNameId(name);
            if (nodeId == -1) continue;
            ++leaves;
            if (mover) {
                mc2_mover_lamps::registerLamps(shape, nodeId, src.nodeIds, src.lights, src.slots, mc2_spotlight_diag::Mech, this);
            } else {
                const int n = std::max(1, mc2_cone_glow::GetNodeBeams(shape, nodeId, nullptr, 8));
                for (int b = 0; b < n; ++b) {
                    TG_LightPtr light = makeBuildingLight();
                    const long slot = eye->addWorldLight(light);
                    if (slot < 0) { std::free(light); break; }
                    src.nodeIds.push_back(nodeId); src.lights.push_back(light); src.slots.push_back(DWORD(slot));
                    mc2_spotlight_diag::tag_slot(eye, slot, mc2_spotlight_diag::Bldg, this);
                }
            }
        }
        if (!leaves && fallback) {
            TG_LightPtr light = makeBuildingLight();
            const long slot = eye->addWorldLight(light);
            if (slot >= 0) {
                src.manual = true; src.manualBeam = *fallback;
                src.nodeIds.push_back(-1); src.lights.push_back(light); src.slots.push_back(DWORD(slot));
                mc2_spotlight_diag::tag_slot(eye, slot, mover ? mc2_spotlight_diag::Mech : mc2_spotlight_diag::Bldg, this);
            } else std::free(light);
        }
        std::printf("toy_scene lamps %s: spotlight_leaves=%d lights=%zu route=%s\n", label, leaves, src.lights.size(),
                    src.manual ? "authored-by-scene (no SpotLight_ leaf)" : "model SpotLight_ leaf");
        sources.push_back(std::move(src));
    }
    // After the shapes are posed for this frame. `night` gates every lamp as the mission's owners gate theirs.
    void update(const mc2::tgl::ViewUniforms& view, bool night, float nightFactor, bool glow, bool report) {
        for (auto& src : sources) {
            mc2_mover_lamps::LampCursor cursor;
            long beamNode = -2;
            int beamIdx = 0, nBeams = 0;
            mc2_cone_glow::NodeBeam beams[8];
            for (size_t k = 0; k < src.lights.size(); ++k) {
                TG_LightPtr light = src.lights[k];
                glm::vec3 childPos(0);
                bool aimed = false;
                bool first = false;
                if (src.manual) {
                    mc2_cone_glow::ConfigureBeamLight(light, src.manualBeam);
                    childPos = src.manualBeam.apex;
                    aimed = true;
                } else {
                    childPos = nodePositionMc2(src.shape, src.nodeIds[k]);
                    if (src.mover) {
                        aimed = cursor.next(src.shape, src.nodeIds[k], light, childPos);
                        first = cursor.lampIdx == 0;
                        if (report) std::printf("toy_scene lamp %s k=%zu aimed=%d pos=%.1f,%.1f,%.1f aim=%.2f,%.2f,%.2f\n", src.label.c_str(), k,
                                                aimed ? 1 : 0, childPos.x, childPos.y, childPos.z,
                                                cursor.lamps[std::min(cursor.lampIdx, mc2_mover_lamps::kMaxLamps - 1)].aim.x,
                                                cursor.lamps[std::min(cursor.lampIdx, mc2_mover_lamps::kMaxLamps - 1)].aim.y,
                                                cursor.lamps[std::min(cursor.lampIdx, mc2_mover_lamps::kMaxLamps - 1)].aim.z);
                    } else {
                        if (src.nodeIds[k] != beamNode) {
                            beamNode = src.nodeIds[k]; beamIdx = 0;
                            nBeams = mc2_cone_glow::GetNodeBeams(src.shape, beamNode, beams, 8);
                        } else ++beamIdx;
                        first = beamIdx == 0;
                        light->spotCosOuter = 0.0f;
                        if (beamIdx < nBeams && beams[beamIdx].aim.z <= 0.15f) {
                            mc2_cone_glow::ConfigureBeamLight(light, beams[beamIdx]);
                            childPos = beams[beamIdx].apex;
                            aimed = true;
                        } else light->SetFalloffDistances(20.0f, 80.0f);
                        if (report) std::printf("toy_scene lamp %s k=%zu beams=%d aimed=%d pos=%.1f,%.1f,%.1f\n", src.label.c_str(), k, nBeams,
                                                aimed ? 1 : 0, childPos.x, childPos.y, childPos.z);
                    }
                }
                light->SetPosition(&childPos);
                light->active = night;
                light->ownerEnabled = night ? 1 : 0;
                if (night && glow && first && !src.manual)
                    mc2_cone_glow::QueueConeGlow(view, src.shape, src.nodeIds[k], light->GetaRGB(), nightFactor, src.mover);
            }
        }
    }
    void release() {
        for (auto& src : sources) {
            for (size_t k = 0; k < src.lights.size(); ++k) {
                if (eye) eye->removeWorldLight(src.slots[k], src.lights[k]);
                std::free(src.lights[k]);
            }
            src.lights.clear();
        }
        sources.clear();
    }
};

// The detail scene's colormap: grass, dirt, rock, sand in four hard-edged bands (north-south seams the detail normals must cross cleanly).
void paintDetailBands(std::vector<uint8_t>& rgba, int side) {
    const uint8_t classes[4][3] = {{70, 104, 52}, {120, 92, 62}, {112, 106, 98}, {176, 160, 118}};
    for (int j = 0; j < side; ++j) for (int i = 0; i < side; ++i) {
        const uint8_t* c = classes[std::min(3, i * 4 / side)];
        uint8_t* px = &rgba[(size_t(j) * side + i) * 4];
        px[0] = c[0]; px[1] = c[1]; px[2] = c[2]; px[3] = 255;
    }
}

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
    std::string scene = "patch";
    bool cameraGiven = false, presetGiven = false;
    float time = -1.f;      // fixed scene clock in seconds (mech loop, walk cycle, water, wave phase); < 0 = frame / 60
    float phase = -1.f;     // shoreline wave phase as a fraction of one swash cycle (0, 0.25, 0.5, 0.75 ...); < 0 = follow the clock
    float sweep = 0.f;      // degrees per second the field searchlight turns about its post (the beam, pool and glow follow)
    // MODDING-11.3 prototype: --deform crater:X,Y,R[,D[,SEED]] stamps an impact crater into a 4x visual height bake of the patch (the surface
    // the LOD0 terrain draws, hi-res mode 1); the sim heights are not touched. --deform-ramp S forms it over S seconds of the scene clock;
    // --deform-probe floor|lift|park puts the preview sphere at the crater centre for the GPU depth check (floor: centred on the stamped floor,
    // half buried; lift: resting on it; park: hidden, the diff baseline).
    bool deformOn = false;
    mc2deform::Crater deform;
    float deformRamp = 0.f;
    int deformProbe = 0;    // 0 none, 1 floor, 2 lift, 3 park
    std::string forestTree = "data/tgl/pine1.tgl";   // the tree type of prop 0 and the forest (a mission's trees have alpha cutouts: pick one that does)
    float forestRadius = 0.f;   // > 0: scatter the forest inside this radius (world units) of the patch centre, else over the whole patch
    int forest = 0;         // fixed-seed pine instances scattered over the land, each registered in the static-prop registry like a mission tree
    int sequence = 0;       // > 0: save this many consecutive frames from --capture-at as <capture>_NNNN.png
    float seqDt = 0.05f;    // scene seconds between sequence frames
    float yawRate = 0.f;    // degrees per second the camera orbits with the clock (motion sequences)
    bool glow = true;       // queue the lamp cone glow (the mission's light shaft)
    std::string mech = "auto";   // mech model with a lamp: a stock name, or auto = the first stock mech that has a SpotLight_ leaf
    std::string mission = "mc2_01";   // the mission whose tuning profile the scene runs under (--mission NAME; "toy_scene" = no profile)
    float fogExtent = -1.f;   // map half extent the fog/out-of-bounds passes see; <0 = the patch edge, 0 = fog off
    bool atlasUnorm = true;   // the mission samples its colormap as plain UNORM (box run toy-scene-10: sRGB decode here left the ground 2.4x too dark); --atlas-srgb opts back
    bool focusMuzzle = false;   // FX loop: the orbit target is the first shot's muzzle (same-pose comparison with a game capture framed on the firing mech)
    bool beamsOnly = false;   // FX loop: skip the gosFX layer (muzzle flare, impact sparks, water puffs)
    bool solo = false, hasPropAt = false;
    float propAt[2] = {0, 0};
    bool bare = false;        // FX loop: terrain, water and sky only (no mech, props or lamp rig), so an effect sits on what a mission shows
    bool noEye = false;       // bisect: leave the mission camera global null (as the first toy did)
    int debugView = -2;     // terrain debug view (gos_SetTerrainDebugMode: 2 raw colormap, 4 material weights, 10 height normal); -2 = leave
    int toggleShadowQuality = 0;   // PERF-09 loop: every N frames publish shadowQuality High <-> Medium (the live-apply path), 0 = off
    int mechMode = 2;       // 0 stand, 1 walk in place, 2 walk the loop around the pole lamp (night-lamp scene)
    std::string watchSrc;   // --watch-src DIR: hot-reload the terrain and water shaders whenever a GLSL file under DIR changes (the iteration loop)
    std::string fx;       // --fx LIST: stock beam weapons (mlaser,laser,mpulse,pulse,blue | all) fired on a loop through the game's own beam draw
    bool hasFxLine = false, hasCamTarget = false;   // FX loop: --fx-line puts every shot on one explicit line; --cam-target aims the orbit camera (a game capture's geometry)
    struct FxLine {
        std::array<float, 6> endpoints{};   // muzzle and target x,y,height above terrain
        std::optional<glm::vec3> launch;     // optional stock projectile launch point, with absolute patch-local z
    };
    std::vector<FxLine> fxLines;
    float camTarget[3] = {0, 0, 0};         // orbit target x,y,height-above-ground
    std::string fxTune;   // --fx-tune FILE: "key=value" lines, including optional shot.root_seed and shot.muzzle_seed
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
        else if (a == "--scene") { if (!value(o.scene) || !toy_scene::findScene(o.scene)) return false; }
        else if (a == "--time") { std::string v; if (!value(v)) return false; o.time = std::strtof(v.c_str(), nullptr); }
        else if (a == "--phase") { std::string v; if (!value(v)) return false; char* end = nullptr; o.phase = std::strtof(v.c_str(), &end); if (*end || !(o.phase >= 0.f && o.phase <= 1.f)) return false; }
        else if (a == "--yaw-rate") { std::string v; if (!value(v)) return false; o.yawRate = std::strtof(v.c_str(), nullptr); }
        else if (a == "--sweep") { std::string v; if (!value(v)) return false; o.sweep = std::strtof(v.c_str(), nullptr); }
        else if (a == "--deform") { std::string v; std::optional<mc2deform::Crater> parsed; if (!value(v) || !(parsed = mc2deform::parseCrater(v))) return false; o.deform = *parsed; o.deformOn = true; }
        else if (a == "--deform-ramp") { std::string v; if (!value(v)) return false; o.deformRamp = std::max(0.f, std::strtof(v.c_str(), nullptr)); }
        else if (a == "--deform-probe") {
            std::string v; if (!value(v)) return false;
            o.deformProbe = v == "floor" ? 1 : v == "lift" ? 2 : v == "park" ? 3 : 0;
            if (o.deformProbe == 0) return false;
        }
        else if (a == "--forest-tree") { if (!value(o.forestTree)) return false; }
        else if (a == "--forest-radius") { std::string v; if (!value(v)) return false; o.forestRadius = std::strtof(v.c_str(), nullptr); }
        else if (a == "--forest") { if (!number(o.forest, 0, 60000)) return false; }
        else if (a == "--sequence") { if (!number(o.sequence, 1, 600)) return false; }
        else if (a == "--seq-dt") { std::string v; if (!value(v)) return false; o.seqDt = std::strtof(v.c_str(), nullptr); }
        else if (a == "--mission") { if (!value(o.mission)) return false; }
        else if (a == "--tag") { std::string v; if (!value(v)) return false; }   // names a run (distinct output files); no effect on the picture
        else if (a == "--toggle-shadow-quality") { if (!number(o.toggleShadowQuality, 1, 100000)) return false; }
        else if (a == "--no-glow") o.glow = false;
        else if (a == "--mech") { if (!value(o.mech)) return false; }
        else if (a == "--mech-mode") { if (!number(o.mechMode, 0, 2)) return false; }
        else if (a == "--no-eye") o.noEye = true;
        else if (a == "--bare") o.bare = true;
        else if (a == "--solo") { o.bare = true; o.solo = true; }   // bare scene plus prop 0 only (tree lighting comparison)
        else if (a == "--prop-at") { std::string v; if (!value(v) || std::sscanf(v.c_str(), "%f,%f", &o.propAt[0], &o.propAt[1]) != 2) return false; o.hasPropAt = true; }
        else if (a == "--beams-only") o.beamsOnly = true;
        else if (a == "--focus-muzzle") o.focusMuzzle = true;
        else if (a == "--atlas-unorm") o.atlasUnorm = true;
        else if (a == "--atlas-srgb") o.atlasUnorm = false;
        else if (a == "--env") {   // NAME=VALUE for the engine's gates (e.g. MC2_SHADOW_DEBUG_MODE=6), set before anything reads them
            std::string v; if (!value(v)) return false;
            const auto eq = v.find('=');
            if (eq == std::string::npos) return false;
#ifdef _WIN32
            _putenv_s(v.substr(0, eq).c_str(), v.c_str() + eq + 1);
#else
            setenv(v.substr(0, eq).c_str(), v.c_str() + eq + 1, 1);
#endif
        }
        else if (a == "--fx-line") {
            std::string v;
            if (!value(v)) return false;
            Options::FxLine line;
            auto& l = line.endpoints;
            glm::vec3 launch;
            const int n = std::sscanf(v.c_str(), "%f,%f,%f,%f,%f,%f,%f,%f,%f", &l[0], &l[1], &l[2], &l[3], &l[4], &l[5],
                &launch.x, &launch.y, &launch.z);
            if (n != 6 && n != 9) return false;
            if (!toy_scene::allFinite(l.data(), 6) || (n == 9 && !toy_scene::allFinite(&launch.x, 3))) return false;   // groundAt() indexes the grid with these
            if (n == 9) line.launch = launch;
            o.fxLines.push_back(line);
            o.hasFxLine = true;
        }
        else if (a == "--cam-target") { std::string v; if (!value(v) || std::sscanf(v.c_str(), "%f,%f,%f", &o.camTarget[0], &o.camTarget[1], &o.camTarget[2]) != 3 || !toy_scene::allFinite(o.camTarget, 3)) return false; o.hasCamTarget = true; }
        else if (a == "--center") {   // mission vertex column,row the patch is centred on (the stock map is 100 x 100)
            std::string v; if (!value(v)) return false;
            if (std::sscanf(v.c_str(), "%d,%d", &gCenterX, &gCenterY) != 2) return false;
        }
        else if (a == "--res") { std::string v; if (!value(v) || std::sscanf(v.c_str(), "%dx%d", &gW, &gH) != 2 || gW < 64 || gH < 64 || gW > 8192 || gH > 8192) return false; }
        else if (a == "--hfov") { std::string v; if (!value(v)) return false; gHfov = std::strtof(v.c_str(), nullptr); if (!(gHfov > 5.f && gHfov < 150.f)) return false; }
        else if (a == "--patch") { int n = 0; if (!number(n, 3, kMaxSide)) return false; gSide = n; gHalf = (gSide - 1) * gStep * .5f; }
        else if (a == "--crop") { if (!number(gCropMax, 64, 4096)) return false; }
        else if (a == "--fog-extent") { std::string v; if (!value(v)) return false; o.fogExtent = std::strtof(v.c_str(), nullptr); }
        else if (a == "--debug-view") { std::string v; if (!value(v)) return false; o.debugView = int(std::strtol(v.c_str(), nullptr, 10)); }
        else if (a == "--preset") { if (!value(o.preset) || !toy_scene::findPreset(o.preset)) return false; o.presetGiven = true; }
        else if (a == "--camera") { toy_scene::OrbitCamera probe; if (!value(o.camera) || !toy_scene::parseCameraSpec(o.camera, probe)) return false; o.cameraGiven = true; }
        else if (a == "--ui") o.ui = true;
        else if (a == "--no-ui") o.ui = false;
        else if (a == "--tune") o.tune = true;
        else if (a == "--fx") { if (!value(o.fx)) return false; }
        else if (a == "--fx-tune") { if (!value(o.fxTune)) return false; }
        else if (a == "--reload") { if (!value(o.reload)) return false; o.tune = true; }
        else if (a == "--watch") { o.watchSrc = "shaders/vulkan"; o.tune = true; }
        else if (a == "--watch-src") { if (!value(o.watchSrc)) return false; o.tune = true; }
        else if (a == "--reload-at") { if (!number(o.reloadAt, 1, 100000)) return false; }
        else return false;
    }
    if (const auto* scene = toy_scene::findScene(o.scene)) {   // a scene supplies the preset and camera the command line left out
        if (!o.presetGiven) o.preset = scene->preset;
        if (!o.cameraGiven) o.camera = scene->camera;
    }
    if (!o.capture.empty()) {
        o.headless = true;
        o.ui = false;
        o.screenshot = o.capture + ".ppm";
        if (!o.frames) o.frames = o.captureAt + 2;
        o.frames = std::max(o.frames, o.captureAt + 1 + (o.sequence > 0 ? o.sequence + 1 : 0));
    } else if (!o.screenshot.empty() && !o.frames) {
        o.captureAt = 3;
        o.frames = 12;
    }
    return !(o.headless && !o.frames);
}
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // a crash must not eat the diagnostics
    const auto start = std::chrono::steady_clock::now();
    Options options;
    if (!parseArgs(argc, argv, options)) {
        std::fprintf(stderr,
            "Usage: mc2_toy_scene [--capture out.png] [--scene patch|nightlamp|shoreline|detail] [--frames N] [--capture-at N] "
            "[--preset day|dusk|night] [--camera <bookmark>|yaw,elev,dist] [--time S] [--phase 0..1 (fraction of a swash cycle)] [--yaw-rate DEG_PER_S] "
            "[--deform crater:X,Y,R[,D[,SEED]] [--deform-ramp S] [--deform-probe floor|lift|park]] "
            "[--mech auto|<name>] [--mech-mode 0|1|2] [--no-glow] [--debug-view N] [--no-ui|--ui] [--tune] [--reload Terrain|Water --reload-at N] "
            "[--fx PRESET] [--fx-line mx,my,mh,tx,ty,th[,lx,ly,lz]] [--fx-tune FILE] "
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
    if (headless) {   // the capture harness's pins: fixed render clock, fixed seeds (a toy run is a proof, two runs must agree); an explicit --env wins
        const char* const pins[][2] = {{"MC2_SMOKE_FIXED_TIMESTEP", "1"}, {"MC2_SMOKE_SEED", "0xC0FFEE"}, {"MC2_DETERMINISTIC_RNG", "1"}};
        for (const auto& pin : pins) {
#ifdef _WIN32
            if (!std::getenv(pin[0])) _putenv_s(pin[0], pin[1]);
#else
            setenv(pin[0], pin[1], 0);
#endif
        }
        SmokeMode::parseArgs(argc, argv);   // latch the pins: without it the render clock stays SDL_GetTicks (cloud shadows scroll in real time) and two runs never agree
    }
    const auto captureFrame = std::to_string(options.captureAt);
    if (screenshot) {
        std::error_code staleIgnored;
        std::filesystem::remove(screenshot, staleIgnored);   // an image from an earlier run must not pass for this run's capture
        dumpPath.emplace(screenshot);
        if (options.sequence <= 0) dumpFrame.emplace(captureFrame.c_str());   // a sequence takes every frame: the dump is rewritten each present
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
    for (const auto& r : mc2::options::publishFromInstall())   // options.cfg + MC2_OPTIONS_OVERRIDE, as the game publishes them before its renderer exists
        std::fprintf(stderr, "toy_scene options rejected key=%.*s\n", int(r.key.size()), r.key.data());
    Environment.screenWidth = gW; Environment.screenHeight = gH;
    Environment.drawableWidth = gW; Environment.drawableHeight = gH;
    auto window = graphics::create_window("MC2 Toy Scene", gW, gH, true);
    if (!window) { SDL_Quit(); return 1; }
    initVulkanBackend(window, gW, gH);
    gos_CreateRenderer(window, gW, gH);
    GuiRuntime::Init();
    auto& context = mc2vk::getOrCreateEngineVulkanContext();
    auto& present = mc2vk::getOrCreateEnginePresentVk();
    if (!context.valid() || !present.valid() || !getGosPostProcess()) return 1;
    const double deviceMs = msSince(start);
    visualTuning_applyProfile(options.mission.c_str());   // the per-mission lighting/tuning profile a mission load applies
    context.beginFrame();
    StockArchives archives;
    const auto* sceneInfo = toy_scene::findScene(options.scene);
    const auto sceneKind = sceneInfo->kind;
    const bool synthetic = sceneKind != toy_scene::SceneKind::Patch;
    static PatchHeights heights{};   // static: a 129 x 129 patch does not fit comfortably on the stack
    float heightDatum = 0;
    static PatchWater water;
    bool stockTerrain = false;
    if (!synthetic) {
        stockTerrain = loadTerrainPatch(heights, heightDatum);
        if (stockTerrain) water.load(heights, heightDatum);
    } else {
        // Synthetic scenes: a 17 x 17 patch of 64 wu quads (1024 wu across), closed-form heights, no mission data.
        gSide = 17; gStep = 64.f; gHalf = (gSide - 1) * gStep * .5f;
        for (int j = 0; j < gSide; ++j) for (int i = 0; i < gSide; ++i)
            heights[j * gSide + i] = toy_scene::sceneHeight(sceneKind, i * gStep - gHalf, gHalf - j * gStep);
        stockTerrain = true;
        if (sceneKind == toy_scene::SceneKind::Shoreline) water.loadSynthetic(heights, 0.f);
    }
    std::printf("toy_scene scene=%s terrain=%s water_elevation=%.2f patch=%dx%d step=%.0f\n", options.scene.c_str(),
                synthetic ? "synthetic" : (stockTerrain ? "mc2_01" : "flat preview"), water.elevation, gSide, gSide, gStep);
    std::printf("toy_scene mission_patch map_side=%d first_vertex=%d,%d height_datum=%.3f\n", gMapSide, gFirstX, gFirstY, heightDatum);
    // MODDING-11.3: the deformed surface is the 4x visual bake the LOD0 patch draws in hi-res mode 1 (terrain_hires_near_vs.slang
    // hiresSurfaceHeight); mode 1 needs quadCount * 4 + 1 <= 255 (vulkan_terrain_island_run.cpp resolveVisualMode), so at most --patch 64.
    const int deformSide = mc2deform::fineSide(gSide);
    const float deformSpacing = gStep * .25f;
    static std::vector<float> deformBase, deformFine;
    static mc2terrain::TerrainFieldStore deformFields;   // toy-owned: the game's store keeps its own bake
    float deformAmount = -1.f;                            // the amount the bake holds (< 0: not baked yet)
    if (options.deformOn) {
        if (synthetic) {   // synthetic scenes use a 64 wu step; hiresNearClip lays the fine grid at the stock 32 wu (128 wu coarse step) only
            std::fprintf(stderr, "toy_scene FAIL: --deform needs the patch scene (128 wu coarse step), got scene %s\n", options.scene.c_str());
            return 2;
        }
        if ((gSide - 1) * 4 + 1 > 255) {
            std::fprintf(stderr, "toy_scene FAIL: --deform needs --patch 64 or less (hi-res mode 1 limit), got %d\n", gSide);
            return 2;
        }
        deformBase.assign(size_t(deformSide) * deformSide, 0.f);
        mc2deform::fineFromCoarse(heights.data(), gSide, deformBase.data());
        std::printf("toy_scene deform crater=%.0f,%.0f R=%.0f D=%.1f seed=%u reach=%.0f ramp=%.2f bake=%dx%d spacing=%.0f\n", options.deform.cx,
                    options.deform.cy, options.deform.radius, options.deform.depth, options.deform.seed, mc2deform::reach(options.deform),
                    options.deformRamp, deformSide, deformSide, deformSpacing);
    }
    // The mission's map side, so the play area the shared lighting reads covers the patch (zero would make everything out of bounds).
    Terrain::worldUnitsMapSide = 2.0f * (gHalf + 2.0f * 128.0f + 64.0f);
    mc2::textures::startSources();
    mc2::VkSceneRenderer::start();   // the legacy submission queues the lamp cone glow draws into
    mc2::renderSubmissions().startVertices();   // the vertex store those triangles are filled into
    // The mission's detail-normal array (mat0-5 + forest + beach sand sidecars), loaded by the mission's own loader template into the
    // terrain field store. Without it the terrain shader falls back to flat normals and no sand layer.
    bool cookedNormals = false;
    if (auto* fields = gos_TerrainFieldStore()) {
        const char* normalNames[9] = {"mat0_normal", "mat1_normal", "mat2_normal", "mat3_normal", "mat4_normal",
                                      "mat5_normal", "mat6_normal", "mat7_normal", "mat8_normal"};
        std::vector<RenderCore::KtxImage> cooked(8);
        cookedNormals = mc2::terrain::loadCookedNormals(std::span(cooked), false, false,
            [&](int mat, bool alt) {
                const std::string own = std::string("data/textures/") + normalNames[mat] + ".tga";
                const char* source = alt ? (mat == 7 ? mc2::terrain::kBeachSandSource : mat == 6 ? mc2::terrain::kForestFloorSource :
                                            mat == 1 ? mc2::terrain::kGrassTurfSource : mc2::terrain::kDirtSandSource) : own.c_str();
                return mc2::textures::loadCookedSidecar(source);
            },
            [&](std::span<const RenderCore::KtxImage> layers) { return fields->setMaterialNormals(layers); });
        if (!cookedNormals) fields->setMaterialNormals({});
    }
    if (mc2_diag::tagRequested("SPLATTING")) std::printf("[SPLATTING] cooked detail normals: %s\n", cookedNormals ? "cooked sidecars" : "absent, flat detail normals");
    // The lamp mech: the stock model with a SpotLight_ leaf (auto), or the one named; the patch scene keeps the Atlas.
    std::unique_ptr<TG_TypeMultiShape> atlasType;
    std::unique_ptr<TG_AnimateShape> atlasWalk;
    std::unique_ptr<TG_MultiShape> atlas;
    std::string mechName;
    DWORD atlasTexture = 0xffffffffu;
    auto& mechBatcher = GpuMechBatcher::instance();
    const bool wantMech = !options.bare && (sceneKind == toy_scene::SceneKind::Patch || sceneKind == toy_scene::SceneKind::NightLamp);
    if (wantMech) {
        const std::string requested = options.mech != "auto" ? options.mech : (sceneKind == toy_scene::SceneKind::NightLamp ? "auto" : "atlas");
        const char* candidates[] = {"anubis", "madcat", "thor", "atlas", "hunchback", "bushwacker", "vulture", "catapult", "raven", "uller",
                                    "werewolf", "zeus", "cougar", "cyclops", "highlander", "shadowcat", "starslayer", "wolfhound", "jaegermech"};
        const auto hasLamp = [](TG_MultiShape* shape) {
            for (int i = 0; i < shape->GetNumShapes(); ++i) {
                const TG_ShapeRec* rec = shape->GetShapeRec(i);
                if (rec && rec->node && rec->node->GetIsSpotlight()) return true;
            }
            return false;
        };
        for (const char* name : candidates) {
            if (requested != "auto" && requested != name) continue;
            auto type = std::make_unique<TG_TypeMultiShape>();
            auto walk = std::make_unique<TG_AnimateShape>();
            if (type->LoadBinaryCopy((std::string("data/tgl/") + name + ".tgl").c_str()) != 0) continue;
            std::unique_ptr<TG_MultiShape> probe(type->CreateFrom());
            const bool lamp = probe && hasLamp(probe.get());
            std::printf("toy_scene mech_candidate=%s lamp_leaf=%d\n", name, lamp ? 1 : 0);
            if (requested == "auto" && !lamp) continue;
            if (walk->LoadBinaryCopy((std::string("data/tgl/") + name + "walk.agl").c_str()) != 0 || walk->GetNumFrames() <= 0) continue;
            probe.reset();
            atlasType = std::move(type);
            atlasWalk = std::move(walk);
            mechName = name;
            break;
        }
        if (!mechName.empty()) {
            atlas.reset(atlasType->CreateFrom());
            atlasWalk->SetAnimationState(atlas.get());
            char name[256]{};
            atlasType->GetTextureName(0, name, sizeof(name));
            const auto path = (std::filesystem::path("data/tgl/128") / name).generic_string();
            atlasTexture = mc2::textures::load(path.c_str(), gos_Texture_Solid, gosHint_DontShrink);
            mechBatcher.registerVehicleType(atlasType.get());
            mechBatcher.finalizeGeometry();
        }
    }
    std::printf("toy_scene mech=%s\n", atlas ? mechName.c_str() : "none");
    auto& batcher = GpuStaticPropBatcher::instance();
    // The objects are placed on land above the water line, spread around the patch centre.
    const float landLine = water.recipes.empty() ? -1e9f : water.elevation + 3.f;
    const auto place = [&](float preferredX, float preferredY) {
        if (synthetic) return glm::vec3(preferredX, preferredY, groundAt(heights, preferredX, preferredY));
        for (int ring = 0; ring < 12; ++ring) for (int step = 0; step < 16; ++step) {
            const float a = step * 6.2831853f / 16.f;
            const float x = std::clamp(preferredX + ring * 40.f * std::cos(a), -gHalf + 60.f, gHalf - 60.f);
            const float y = std::clamp(preferredY + ring * 40.f * std::sin(a), -gHalf + 60.f, gHalf - 60.f);
            if (groundAt(heights, x, y) >= landLine) return glm::vec3(x, y, groundAt(heights, x, y));
        }
        return glm::vec3(preferredX, preferredY, groundAt(heights, preferredX, preferredY));
    };
    const bool nightLamp = sceneKind == toy_scene::SceneKind::NightLamp;
    const glm::vec3 mechSpot = nightLamp ? place(-90, -60) : place(-60, 20);
    glm::vec3 sphereSpot = nightLamp ? place(-40, -110) : sceneKind == toy_scene::SceneKind::Shoreline ? place(70, 120)
                              : sceneKind == toy_scene::SceneKind::Detail ? place(380, 380) : place(10, -170);
    if (options.deformOn && options.deformProbe != 0) {
        // GPU depth check marker: the full crater's bake height at the fine vertex nearest the centre (the floor is flat there at bake spacing).
        std::vector<float> full = deformBase;
        mc2deform::stamp(full.data(), deformSide, -gHalf, gHalf, deformSpacing, options.deform);
        const int fx = std::clamp(int(std::lround((options.deform.cx + gHalf) / deformSpacing)), 0, deformSide - 1);
        const int fy = std::clamp(int(std::lround((gHalf - options.deform.cy) / deformSpacing)), 0, deformSide - 1);
        const float floorZ = full[size_t(fy) * deformSide + fx];
        constexpr float kProbeRadius = 10.f;   // makeMesh's sphere radius; the mesh's base sits on its spot
        sphereSpot = glm::vec3(fx * deformSpacing - gHalf, gHalf - fy * deformSpacing,
                               options.deformProbe == 1 ? floorZ - kProbeRadius : options.deformProbe == 2 ? floorZ : -50000.f);
        std::printf("toy_scene deform probe=%s at %.0f,%.0f,%.2f floor=%.2f ground=%.2f\n",
                    options.deformProbe == 1 ? "floor" : options.deformProbe == 2 ? "lift" : "park", sphereSpot.x, sphereSpot.y, sphereSpot.z,
                    floorZ, deformBase[size_t(fy) * deformSide + fx]);
    }
    // Props: index 0 pine, 1 turret, 2 searchlight, 3 lamp post (the patch scene's set); the synthetic scenes use only what they show.
    StockProp props[] = {{options.forestTree.c_str(), nightLamp ? place(70, -70) : place(200, 90)},
                         {"data/tgl/mediumautocannonturret.tgl", nightLamp ? place(-70, 90) : place(150, -150)},
                         {"data/tgl/d_spotlightcontrol.tgl", nightLamp ? place(190, 40) : place(-240, -120)},
                         {"data/tgl/d_lightpost.tgl", nightLamp ? place(0, 0) : place(-180, 180)}};
    const bool propWanted[] = {options.solo || !options.bare && (!synthetic || nightLamp || sceneKind == toy_scene::SceneKind::Shoreline), !options.bare && (!synthetic || nightLamp),
                               !options.bare && (!synthetic || nightLamp), options.solo || !options.bare && (!synthetic || nightLamp)};   // solo keeps the lamp post out of view: a tree-only scene has no alpha-OFF material group (the albedo array is never imported, the tree draws flat teal)
    if (sceneKind == toy_scene::SceneKind::Shoreline) props[0].position = place(140, 260);
    if (options.hasPropAt) props[0].position = place(options.propAt[0], options.propAt[1]);
    if (options.solo) props[3].position = place(400, 400);
    int propIndex = 0;
    for (auto& prop : props) {
        const bool loaded = propWanted[propIndex++] && prop.load();
        std::printf("toy_scene prop=%s %s at %.0f,%.0f,%.1f\n", prop.file, loaded ? "loaded" : "not used", prop.position.x, prop.position.y, prop.position.z);
    }
    std::printf("toy_scene mech at %.0f,%.0f,%.1f sphere at %.0f,%.0f,%.1f\n", mechSpot.x, mechSpot.y, mechSpot.z,
                sphereSpot.x, sphereSpot.y, sphereSpot.z);
    std::unique_ptr<TG_TypeMultiShape> mesh;
    std::vector<GpuStaticPropInstance> casters;
    std::vector<std::pair<size_t, size_t>> propCasters;   // per prop: first caster index and count (the swept prop rewrites its own)
    // Props the way a mission feeds them: one multi-shape per object, first submitted through the batcher (the full-bake frame), then
    // registered in GpuStaticPropRegistry and replayed with markVisibleChecked + flush each frame. Only the swept searchlight
    // (its pose changes every frame, so it cannot be a static recipe) and the material preview sphere stay on the caster path.
    struct RegisteredProp {
        TG_MultiShape* shape = nullptr;
        GpuStaticPropPopulation population = GpuStaticPropPopulation::Building;
        const char* name = nullptr;
        float extent = 0.f;
        int32_t recipe = -1;
    };
    std::vector<RegisteredProp> registered;
    bool staticBakeFed = false;
    std::vector<std::unique_ptr<TG_MultiShape>> forestShapes;
    uint32_t forestRng = 0x9e3779b9u;   // fixed seed: two runs place the same trees
    const auto forestNext = [&forestRng]() { forestRng ^= forestRng << 13; forestRng ^= forestRng >> 17; forestRng ^= forestRng << 5; return forestRng; };
    ModelOverrideRecord material;
    ModelOverrideRecord treeMaterial;   // a glb tree registers as the game's override trees do: class wood, per slot MASK ("a_" cutout texture) or OPAQUE (bark), so bark is not a leaf packet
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
    // Colormap: height bands for the mission patch; the detail scene lays the four ground classes side by side with hard edges so the
    // class seams of the detail normals are visible; the other synthetic scenes use the height bands against a datum under the ground.
    const float colorDatum = water.recipes.empty() ? (synthetic ? -8.f : -1e9f) : water.elevation;
    int colorSide = 64;
    auto colormap = makeColormap(heights, colorDatum, colorSide);
    bool burnin = false;
    if (sceneKind == toy_scene::SceneKind::Patch) {
        int bs = 0;
        auto crop = loadBurninCrop(bs);
        if (!crop.empty()) { colormap = std::move(crop); colorSide = bs; burnin = true; }
    }
    std::printf("toy_scene colormap=%s side=%d\n", burnin ?"mc2_01.burnin.jpg crop" : "synthetic", colorSide);
    if (sceneKind == toy_scene::SceneKind::Detail) paintDetailBands(colormap, 64);
    // The mission keeps its colormap atlas in the terrain field store and the island cooks the surface and material weights from it
    // (without that the ground classifies as rock and renders dark). The atlas is the sRGB-authored bytes, as the mission stores them.
    if (auto* fields = gos_TerrainFieldStore()) fields->setColormapAtlas(colormap, colorSide, colorSide, options.atlasUnorm ? mc2terrain::ColormapAtlas::kRgba8 : mc2terrain::ColormapAtlas::kRgba8Srgb);   // the mission's cooked colormap is BC7 sRGB: same colour space here
    gos_terrain_lighting::mission_init(gSide * gSide, 256);
    toy_scene::OrbitCamera camera;
    toy_scene::parseCameraSpec(options.camera, camera);
    const bool followMech = options.camera == "lamp-mech";
    const float yawBase = camera.yaw;
    constexpr float kLoopRadius = 130.f, kLoopSpeed = 22.f;
    const float swashSpeed = gos_TerrainShorelineKnobs().swashSpeed;
    float mechYawSign = -1.f, mechYawZero = 1.57079632679f;   // calibrated from the lamp beam once the mech is posed
    camera.target = nightLamp ? std::array<float, 3>{{0, 0, groundAt(heights, 0, 0) + 12.f}}
                              : std::array<float, 3>{{0, 0, groundAt(heights, 0, 0) + (synthetic ? 4.f : 30.f)}};
    const toy_scene::LightPreset* preset = toy_scene::findPreset(options.preset);
    int presetIndex = int(preset - toy_scene::kPresets);
    Lighting lighting;
    ToyCamera toyCamera;
    toyCamera.setup();
    eye = options.noEye ? nullptr : &toyCamera;
    LampRig lamps;
    // A model without a SpotLight_ leaf gets one beam authored by the scene (reported in the log), so the pool path is still exercised.
    mc2_cone_glow::NodeBeam poleBeam{props[3].position + glm::vec3(0, 0, 22.f), glm::vec3(0, 0, -1), 110.f, 0.5f};
    mc2_cone_glow::NodeBeam searchBeam{props[2].position + glm::vec3(0, 0, 30.f), glm::normalize(glm::vec3(-190.f, -40.f, -30.f)), 260.f, 0.97f};
    if (!options.bare && (nightLamp || sceneKind == toy_scene::SceneKind::Patch)) {
        lamps.add(props[3].loaded ? props[3].shape.get() : nullptr, false, "pole-lamp", &poleBeam);
        lamps.add(props[2].loaded ? props[2].shape.get() : nullptr, false, "searchlight", &searchBeam);
        lamps.add(atlas.get(), true, "mech", nullptr);
    }
    if (options.tune) tune_mode::setActive(true);
    const double assetsMs = msSince(start);
    bool running = true, ok = true;
    std::vector<toy_fx::Shot> fxShots;
    if (!options.fx.empty()) {
        fxShots = toy_fx::loadShots(options.fx);
        // The shots land on the ground (or on the water, where the miss effect is the puff): the lane ends sit at the terrain under them.
        for (size_t shotIndex = 0; shotIndex < fxShots.size(); ++shotIndex) {
            auto& shot = fxShots[shotIndex];
            if (stockTerrain && gMapSide > 0) {
                shot.missionOrigin = {(gCenterX - 0.5f * gMapSide) * Terrain::worldUnitsPerVertex,
                                      (0.5f * gMapSide - gCenterY) * Terrain::worldUnitsPerVertex, heightDatum};
            }
            const float ground = groundAt(heights, shot.target.x, shot.target.y);
            shot.water = !water.recipes.empty() && ground < water.elevation;
            shot.target.z = shot.water ? water.elevation : ground + 2.f;
            shot.muzzle.z = groundAt(heights, shot.muzzle.x, shot.muzzle.y) + 14.f;
            shot.launch = shot.muzzle;
            if (options.hasFxLine) {   // an explicit line (a game capture's muzzle and aim point): heights are above the terrain under each end
                shot.oneShot = options.time >= 0.0f;
                const auto& line = options.fxLines[std::min(shot.lineIndex, options.fxLines.size() - 1)];
                const auto& l = line.endpoints;
                shot.muzzle = {l[0], l[1], groundAt(heights, l[0], l[1]) + l[2]};
                const float g = groundAt(heights, l[3], l[4]);
                shot.water = !water.recipes.empty() && g < water.elevation;
                shot.target = {l[3], l[4], shot.water ? water.elevation : g + l[5]};
                shot.launch = line.launch.value_or(shot.muzzle);
            }
        }
        if (options.focusMuzzle && !fxShots.empty()) camera.target = {fxShots[0].muzzle.x, fxShots[0].muzzle.y, fxShots[0].muzzle.z};
        std::printf("toy_scene fx shots=%zu (%s)\n", fxShots.size(), options.fx.c_str());
        if (!options.beamsOnly) std::printf("toy_scene fx effects=%d\n", toy_fx::initEffects() ? 1 : 0);
    }
    if (options.hasCamTarget) camera.target = {options.camTarget[0], options.camTarget[1], groundAt(heights, options.camTarget[0], options.camTarget[1]) + options.camTarget[2]};
    bool captureFrameReached = false;   // set when the loop renders --capture-at: the screenshot is only this run's proof if it got there
    while (running) {
        if (options.toggleShadowQuality > 0 && g_mc2RenderFrame > 0 && g_mc2RenderFrame % unsigned(options.toggleShadowQuality) == 0) {
            mc2::options::RenderOptions next = mc2::options::current();
            next.shadowQuality = next.shadowQuality == 2 ? 1 : 2;
            mc2::options::publish(next);
            std::printf("toy_scene shadow_quality_toggle frame=%u option=%d\n", g_mc2RenderFrame, int(next.shadowQuality));
        }
        if (!options.fxTune.empty() && g_mc2RenderFrame % 10 == 0) {   // live tuning: edit the file, the next frames use it
            static std::filesystem::file_time_type stamp{};
            std::error_code ec;
            const auto t = std::filesystem::last_write_time(options.fxTune, ec);
            if (!ec && t != stamp) {
                stamp = t;
                std::ifstream in(options.fxTune);
                std::string line;
                while (std::getline(in, line)) {
                    const auto eq = line.find('=');
                    if (eq == std::string::npos || line[0] == '#') continue;
                    const std::string key = line.substr(0, eq);
                    const bool known = toy_fx::setTuning(key, std::strtof(line.c_str() + eq + 1, nullptr));
                    std::printf("toy_scene fx-tune %s=%s%s\n", key.c_str(), line.c_str() + eq + 1, known ? "" : " (unknown key)");
                }
            }
        }
        // One scene clock drives the mech walk, the mech loop, the water and the orbit: fixed by --time, else frame / 60. No wall clock,
        // so two runs of the same command render the same pixels.
        const float elapsed = options.sequence > 0
            ? std::max(options.time, 0.f) + float(std::max<int>(0, int(g_mc2RenderFrame) + 1 - options.captureAt)) * options.seqDt
            : options.time >= 0.f ? options.time : float(g_mc2RenderFrame) / 60.f;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
        }
        if (!running) break;
        if (headless && msSince(start) > 300000) { std::fprintf(stderr, "toy_scene FAIL: %s (frame %u)\n", "if (headless && msSince(start) > 300000", g_mc2RenderFrame); ok = false; break; }
        ++g_mc2RenderFrame;
        ++turn;
        mc2::render_view::stagingClock().turn = static_cast<int32_t>(turn);   // the clock the cone glow flush compares its queue against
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
            std::printf("toy_scene reload group=%s requested=%d\n", options.reload.c_str(), TuneMode::requestReload(options.reload) ? 1 : 0);
        if (!options.reload.empty() && g_mc2RenderFrame > static_cast<uint32_t>(options.reloadAt) && g_mc2RenderFrame % 30 == 0)
            std::printf("toy_scene reload status=%s swap=%s\n", TuneMode::reloadStatus().c_str(), mc2vk::infra::moduleReloadStatus().c_str());
        if (!options.watchSrc.empty() && g_mc2RenderFrame % 15 == 0) {   // iteration loop: save a shader, the next window prints its GPU ms
            static long long seen = 0, requestedFor = 0;
            static bool primed = false;
            static std::chrono::steady_clock::time_point changedAt;
            static std::string statusBefore;
            long long newest = 0;
            std::error_code ec;
            for (const auto& root : {std::filesystem::path(options.watchSrc), std::filesystem::path(options.watchSrc) / "include",
                                     std::filesystem::path(options.watchSrc) / ".." / "include"})
                for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
                    const auto ext = it->path().extension().string();
                    if (ext != ".frag" && ext != ".vert" && ext != ".glsl" && ext != ".hglsl") continue;
                    const auto t = std::filesystem::last_write_time(it->path(), ec);
                    if (!ec) newest = std::max<long long>(newest, t.time_since_epoch().count());
                }
            if (!primed) { primed = true; seen = newest; TuneMode::setSourceDir(options.watchSrc); }
            else if (newest != seen && newest != requestedFor) {
                const bool terrain = TuneMode::requestReload(options.fx.empty() ? "Terrain" : "Vfx");
                if (terrain) {
                    statusBefore = TuneMode::reloadStatus();
                    requestedFor = newest; changedAt = std::chrono::steady_clock::now();
                    std::printf("toy_scene watch change_detected frame=%u terrain_reload_requested=1\n", g_mc2RenderFrame);
                }
            }
            static bool announced = true;
            if (requestedFor != 0 && requestedFor != seen) { announced = false; seen = requestedFor; }
            if (!announced) {
                const std::string status = TuneMode::reloadStatus();
                if (status != statusBefore && status.find("compiling...") == std::string::npos) {
                    std::printf("toy_scene watch compile_done_ms=%.0f status=%s\n",
                                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - changedAt).count(), status.c_str());
                    announced = true;
                }
            }
        }
        if (rebuild) {
            context.waitIdle("toy material update");
            for (const auto& entry : registered) if (entry.recipe >= 0) GameAdapters::StaticProp::destroyStaticPropByIndex(entry.recipe);
            registered.clear();
            batcher.onMapUnload();
            mesh = makeMesh(plane);
            params.albedoPath = albedo; params.normalPath = normal; params.ormPath = orm;
            batcher.registerMultiShape(mesh.get(), true, &material);
            treeMaterial = ModelOverrideRecord{};
            treeMaterial.overrideClass = "tree"; treeMaterial.manifestDir = ".";
            const bool glbTree = props[0].loaded && std::string_view(props[0].file).size() > 4 && std::string_view(props[0].file).substr(std::string_view(props[0].file).size() - 4) == ".glb";
            if (glbTree) for (DWORD i = 0; i < props[0].type.GetNumTextures(); ++i) {
                char tn[256]{}; props[0].type.GetTextureName(i, tn, sizeof(tn));
                auto& m = treeMaterial.materials.emplace_back();
                m.slot = i; m.materialClass = static_cast<uint32_t>(RenderCore::SurfaceClass::Wood); m.roughness = 0.8f; m.doubleSided = true;   // the game's override trees are doubleSided in models.json; the toy drew them single-sided (back faces culled, normals unturned)
                m.alphaMode = static_cast<uint32_t>(S_strnicmp(tn, "a_", 2) == 0 ? RenderCore::SurfaceAlpha::Mask : RenderCore::SurfaceAlpha::Opaque);
            }
            { int index = 0; for (auto& prop : props) { if (prop.loaded) { const bool own = glbTree && index == 0; batcher.registerMultiShape(&prop.type, own, own ? &treeMaterial : nullptr, index == 0); } ++index; } }   // the pine is the tree; the rest are buildings
            batcher.finalizeGeometry();
            casters.assign(1, {});
            propCasters.clear();
            auto& preview = casters.front();
            for (int i = 0; i < 4; ++i) preview.modelMatrix[i * 5] = 1;
            const glm::vec3 sphereRender = mc2ToRender(sphereSpot + glm::vec3(0, 0, plane ? 1.f : 0.f));
            preview.modelMatrix[3] = sphereRender.x; preview.modelMatrix[7] = sphereRender.y; preview.modelMatrix[11] = sphereRender.z;
            preview.actorTint = mc2::prop_light::kNeutral | 0xffffu;
            int propSlot = 0;
            for (auto& prop : props) {
                const int slot = propSlot++;
                propCasters.emplace_back(casters.size(), 0);   // one entry per prop, loaded or not, so it indexes like props
                if (!prop.loaded) continue;
                glm::vec3 position = mc2ToRender(prop.position);
                glm::quat rotation(1, 0, 0, 0);
                prop.shape->TransformMultiShape_HierarchyOnly(&position, &rotation);
                if (!(slot == 2 && options.sweep != 0.f)) {
                    registered.push_back({prop.shape.get(), slot == 0 ? GpuStaticPropPopulation::Tree : GpuStaticPropPopulation::Building, prop.file,
                                          prop.shape->GetExtentRadius(), -1});
                    continue;
                }
                for (int i = 0; i < prop.shape->GetNumShapes(); ++i) {
                    const auto* leaf = prop.shape->GetShapeRec(i);
                    GpuStaticPropInstance instance{};
                    if (leaf->node && prop.type.GetTypeNode(i)->GetNodeType() == SHAPE_NODE &&
                        batcher.buildRecipeFromShape(leaf->node.get(), leaf->shapeToWorld, 0, 0, 0, &instance))
                        { casters.push_back(instance); ++propCasters.back().second; }
                }
            }
            forestShapes.clear();
            if (options.forest > 0 && props[0].loaded) {
                for (int made = 0, tries = 0; made < options.forest && tries < options.forest * 20; ++tries) {
                    const float span = options.forestRadius > 0.f ? std::min(options.forestRadius, gHalf - 60.f) : gHalf - 60.f;
                    const float x = (forestNext() % 20000u) / 20000.f * span * 2.f - span;
                    const float y = (forestNext() % 20000u) / 20000.f * span * 2.f - span;
                    const float yaw = (forestNext() % 6283u) * 0.001f;
                    const float z = groundAt(heights, x, y);
                    if (z < landLine) continue;
                    forestShapes.emplace_back(props[0].type.CreateFrom());
                    glm::vec3 position = mc2ToRender(glm::vec3(x, y, z));
                    glm::quat rotation = glm::angleAxis(yaw, glm::vec3(0, 1, 0));
                    forestShapes.back()->TransformMultiShape_HierarchyOnly(&position, &rotation);
                    registered.push_back({forestShapes.back().get(), GpuStaticPropPopulation::Tree, props[0].file, forestShapes.back()->GetExtentRadius(), -1});
                    ++made;
                }
                std::printf("toy_scene forest=%zu pines (requested %d)\n", forestShapes.size(), options.forest);
            }
            // No visible preview sphere: the prop island still wants one caster to run, so it is parked far below the map.
            if (options.bare) casters.front().modelMatrix[11] = -50000.f;
            rebuild = false;
        }
        if (options.sweep != 0.f && props[2].loaded && propCasters.size() > 2) {   // the field searchlight turns about its post
            auto& prop = props[2];
            glm::vec3 position = mc2ToRender(prop.position);
            glm::quat rotation = glm::angleAxis(glm::radians(options.sweep) * elapsed, glm::vec3(0, 1, 0));
            prop.shape->TransformMultiShape_HierarchyOnly(&position, &rotation);
            size_t slot = propCasters[2].first;
            for (int i = 0; i < prop.shape->GetNumShapes() && slot < casters.size(); ++i) {
                const auto* leaf = prop.shape->GetShapeRec(i);
                GpuStaticPropInstance instance{};
                if (leaf->node && prop.type.GetTypeNode(i)->GetNodeType() == SHAPE_NODE &&
                    batcher.buildRecipeFromShape(leaf->node.get(), leaf->shapeToWorld, 0, 0, 0, &instance))
                    casters[slot++] = instance;
            }
        }
        // The lamp mech's pose: stands, walks in place, or loops around the pole lamp; the camera may follow it.
        glm::vec3 mechAt = mechSpot;
        float mechHeading = 0.f;
        if (nightLamp && options.mechMode == 2) {
            const auto pose = toy_scene::mechLoopPose(elapsed, 0.f, 0.f, kLoopRadius, kLoopSpeed);
            mechAt = glm::vec3(pose.x, pose.y, groundAt(heights, pose.x, pose.y));
            mechHeading = pose.heading;
        }
        const float waterClock = options.phase >= 0 ? toy_scene::wavePhaseFraction(options.phase, swashSpeed) : elapsed;
        if (options.yawRate != 0.f) camera.yaw = yawBase + options.yawRate * 0.01745329252f * elapsed;
        if (followMech) camera.target = {{mechAt.x, mechAt.y, mechAt.z + 12.f}};
        const auto view = camera.view();
        toyCamera.orbit(float(gW), float(gH), gHfov, camera.yaw, camera.elevation, camera.distance, camera.target.data());
        // worldToClipGL consumes MC2 (z-up) world positions in every pass; shapes carry render-space transforms and the shaders convert.
        const glm::mat4 mc2ToRenderMatrix(glm::vec4(-1, 0, 0, 0), glm::vec4(0, 0, 1, 0), glm::vec4(0, 1, 0, 0), glm::vec4(0, 0, 0, 1));
        const auto vpRows = toyCamera.worldToClipGL();
        const auto vpMc2 = glm::transpose(vpRows);
        const auto vp = vpMc2 * mc2ToRenderMatrix;
        if (const char* dvEnv = std::getenv("MC2_TOY_DV")) {   // lane L: a scene debug view (1 clay, 2 albedo, 3 normals, 4 lighting, 7 sun, 8 sky, 9 bounce, 10 stored sun, 11 live shadow, 12 sky occlusion)
            const int want = std::atoi(dvEnv);
            for (const auto& m : RenderCore::kSceneDebugModes) if (RenderCore::sceneDebugShaderCode(m.mode) == want) RenderCore::sceneDebugView().mode = m.mode;
        }
        lighting.apply(*preset);
        const glm::vec3 lightDir(lighting.dir[0], lighting.dir[1], lighting.dir[2]);
        if (std::getenv("MC2_TOY_CAMLOG")) {   // lane L: the exact frame for the path-traced truth: eye/target (MC2 z-up), sun, fov, tree placement and shapeToWorld
            static bool once = false;
            if (!once) {
                once = true;
                std::printf("[CAMLOG] eye=%.5f,%.5f,%.5f target=%.5f,%.5f,%.5f hfov=%.5f w=%d h=%d sun=%.6f,%.6f,%.6f\n", view.eye[0], view.eye[1], view.eye[2], camera.target[0], camera.target[1], camera.target[2], gHfov, int(gW), int(gH), lighting.dir[0], lighting.dir[1], lighting.dir[2]);
                if (props[0].loaded) {
                    std::printf("[CAMLOG] tree_pos_mc2=%.5f,%.5f,%.5f\n", props[0].position.x, props[0].position.y, props[0].position.z);
                    for (int i = 0; i < props[0].shape->GetNumShapes() && i < 3; ++i) {
                        const auto* leaf = props[0].shape->GetShapeRec(i);
                        std::printf("[CAMLOG] shapeToWorld[%d]=", i);
                        { const glm::mat4 m(leaf->shapeToWorld); for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) std::printf("%.6f%s", m[c][r], (r == 2 && c == 3) ? "\n" : ","); }
                    }
                }
                if (const char* dg = std::getenv("MC2_TOY_DUMPGEOM")) if (props[0].loaded) if (FILE* df = std::fopen(dg, "wb")) {   // lane L lab: the imported pieces as the bake needs them (imported vertex order): per piece nv, nt, texture name[64], pos(3f, shapeToWorld applied), nrm(3f), uv(2f, first triangle that uses the vertex), idx
                    for (int i = 0; i < props[0].shape->GetNumShapes() && i < 64; ++i) {
                        auto* ts = dynamic_cast<TG_TypeShape*>(props[0].type.GetTypeNode(i));
                        if (!ts || ts->GetNumTypeVertices() <= 0) continue;
                        const glm::mat4 m(props[0].shape->GetShapeRec(i)->shapeToWorld); const int nv = ts->GetNumTypeVertices(), nt = int(ts->GetNumTypeTriangles());
                        char tn[64]{}; if (nt > 0) props[0].type.GetTextureName(ts->GetTypeTriangles()[0].localTextureHandle, tn, sizeof(tn));
                        std::vector<float> P(3 * nv), Nn(3 * nv), U(2 * nv, -1.f); std::vector<uint32_t> I(3 * nt);
                        for (int v = 0; v < nv; ++v) { const glm::vec3 p = glm::vec3(m * glm::vec4(ts->GetTypeVertices()[v].position, 1.f)), n = glm::normalize(glm::mat3(m) * ts->GetTypeVertices()[v].normal); for (int k = 0; k < 3; ++k) { P[3 * v + k] = p[k]; Nn[3 * v + k] = n[k]; } }
                        for (int t = 0; t < nt; ++t) { const auto& tr = ts->GetTypeTriangles()[t]; const float uv[6] = {tr.uvdata.u0, tr.uvdata.v0, tr.uvdata.u1, tr.uvdata.v1, tr.uvdata.u2, tr.uvdata.v2};
                            for (int k = 0; k < 3; ++k) { I[3 * t + k] = tr.Vertices[k]; if (U[2 * tr.Vertices[k]] < 0.f) { U[2 * tr.Vertices[k]] = uv[2 * k]; U[2 * tr.Vertices[k] + 1] = uv[2 * k + 1]; } } }
                        const uint32_t hd[2] = {uint32_t(nv), uint32_t(nt)}; std::fwrite(hd, 4, 2, df); std::fwrite(tn, 1, 64, df);
                        std::fwrite(P.data(), 4, P.size(), df); std::fwrite(Nn.data(), 4, Nn.size(), df); std::fwrite(U.data(), 4, U.size(), df); std::fwrite(I.data(), 4, I.size(), df);
                    }
                    std::fclose(df);
                }
                if (props[0].loaded) for (int i = 0; i < props[0].shape->GetNumShapes() && i < 64; ++i) {   // each piece: vertex count and model-space box, and its matrix translation
                    auto* ts = dynamic_cast<TG_TypeShape*>(props[0].type.GetTypeNode(i));
                    if (!ts || ts->GetNumTypeVertices() <= 0) continue;
                    glm::vec3 lo(1e9f), hi(-1e9f);
                    for (int v = 0; v < ts->GetNumTypeVertices(); ++v) { lo = glm::min(lo, ts->GetTypeVertices()[v].position); hi = glm::max(hi, ts->GetTypeVertices()[v].position); }
                    const glm::mat4 m(props[0].shape->GetShapeRec(i)->shapeToWorld);
                    std::printf("[CAMLOG] piece%d verts=%d lo=%.3f,%.3f,%.3f hi=%.3f,%.3f,%.3f xlate=%.3f,%.3f,%.3f\n", i, ts->GetNumTypeVertices(), lo.x, lo.y, lo.z, hi.x, hi.y, hi.z, m[3][0], m[3][1], m[3][2]);
                }
                for (int r = 0; r < 4; ++r) std::printf("[CAMLOG] vpMc2row%d=%.7f,%.7f,%.7f,%.7f\n", r, vpMc2[0][r], vpMc2[1][r], vpMc2[2][r], vpMc2[3][r]);
                std::fflush(stdout);
            }
        }
        gos_SetWorldToClipGL(vpRows);
        gos_SetTerrainCameraPos(view.eye[0], view.eye[1], view.eye[2]);
        if (auto* packets = RenderCore::framePackets().begin(g_mc2RenderFrame)) {
            RenderCore::ViewPacket packet;
            packet.id = RenderCore::kMainSceneViewId;
            packet.frame = g_mc2RenderFrame;
            packet.viewport[2] = float(gW);
            packet.viewport[3] = float(gH);
            std::memcpy(packet.uniforms.worldToClipGL, &vpMc2, sizeof(vpMc2));
            packet.uniforms.cameraWorldPos[0] = view.eye[0];
            packet.uniforms.cameraWorldPos[1] = view.eye[1];
            packet.uniforms.cameraWorldPos[2] = view.eye[2];
            packets->addView(packet);
            RenderCore::framePackets().publish();
        }
        // Local lights (night lamp and searchlight) join the shared terrain/object light pool, as a mission's lamps do.
        gos_terrain_lighting::BeginFrame();
        // The mech first (its lamp leaves need this frame's pose), then every lamp as the mission's owners register and aim them.
        bool mechSubmitted = false;
        const bool frameOne = g_mc2RenderFrame == 1;
        if (atlas) {
            const float frameRate = atlasWalk->GetFrameRate();
            const long frame = options.mechMode == 0 ? 0 : static_cast<long>(elapsed * frameRate) % atlasWalk->GetNumFrames();
            atlas->SetFrameNum(static_cast<float>(frame));
            const auto pose = [&](float rotY) {
                glm::vec3 position = mc2ToRender(mechAt);
                glm::quat rotation = glm::angleAxis(rotY, glm::vec3(0, 1, 0));
                atlas->TransformMultiShape_HierarchyOnly(&position, &rotation);
            };
            const LampSource* moverLamps = nullptr;
            for (const auto& src : lamps.sources) if (src.mover && !src.lights.empty()) moverLamps = &src;
            if (frameOne && nightLamp && moverLamps) {
                // Calibrate the model's facing from its own lamp beam: which way the beam points at yaw 0, and which way yaw turns it.
                const auto aimAngle = [&](float rotY) {
                    pose(rotY);
                    mc2_cone_glow::NodeBeam b[mc2_mover_lamps::kMaxLamps];
                    const long node = moverLamps->nodeIds[0];
                    const int n = mc2_cone_glow::GetMoverBeams(atlas.get(), node, nodePositionMc2(atlas.get(), node), b, mc2_mover_lamps::kMaxLamps);
                    return n > 0 ? std::atan2(b[0].aim.y, b[0].aim.x) : 1e9f;
                };
                const float a0 = aimAngle(0.f), a1 = aimAngle(.5f);
                if (a0 < 1e8f && a1 < 1e8f) {
                    float d = a1 - a0;
                    while (d > 3.14159265f) d -= 6.2831853f;
                    while (d < -3.14159265f) d += 6.2831853f;
                    mechYawSign = d >= 0.f ? 1.f : -1.f;
                    mechYawZero = a0;
                }
                std::printf("toy_scene mech_facing_calibration beam_angle_at_yaw0=%.3f at_yaw0.5=%.3f sign=%.0f\n", a0, a1, mechYawSign);
            }
            float rotY = 0.f;
            if (options.mechMode == 2 && nightLamp) {
                float d = mechHeading - mechYawZero;
                while (d > 3.14159265f) d -= 6.2831853f;
                while (d < -3.14159265f) d += 6.2831853f;
                rotY = mechYawSign * d;
            }
            pose(rotY);
            GpuMechSubmitDesc mech{};
            mech.mechShape = atlas.get();
            mech.slot0TexHandle = atlasTexture;
            mechSubmitted = mechBatcher.submitActor(mech);
            mechBatcher.flush();
        }
        toyCamera.publish(*preset, glm::vec3(camera.target[0], camera.target[1], camera.target[2]), glm::vec3(view.eye[0], view.eye[1], view.eye[2]));
        if (frameOne) std::printf("toy_scene step %s\n", "published");
        mc2::VkSceneRenderer::beginFrame();   // clears the legacy submission queue the lamp glow is queued into
        {
            mc2::tgl::ViewUniforms glowView;
            glowView.worldToClip = glm::transpose(vp);   // legacy row-vector convention over render-space shapes
            glowView.cameraValid = true; glowView.perspective = true; glowView.night = preset->night; glowView.nightFactor = preset->nightFactor;
        if (frameOne) std::printf("toy_scene step %s\n", "submissions-cleared");
            gos_GetViewport(&glowView.viewMulX, &glowView.viewMulY, &glowView.viewAddX, &glowView.viewAddY);
        if (frameOne) std::printf("toy_scene step %s\n", "viewport");
            lamps.update(glowView, preset->night, preset->nightFactor, options.glow, frameOne || g_mc2RenderFrame == unsigned(options.captureAt));
        }
        if (frameOne) std::printf("toy_scene step lamps-updated\n");
        if (!fxShots.empty()) toy_fx::queueLights(fxShots, elapsed, preset->night);
        gos_terrain_lighting::PackAndDispatch();
        if (frameOne) std::printf("toy_scene step packed\n");
        for (const auto& instance : casters) batcher.submitCachedInstance(instance);
        {   // the registry path of a mission tree/building: first frame submit + register, then replay; flush injects the live set before the shadow run
            const uint32_t tint = mc2::prop_light::packWord(1.0f, 0);
            for (auto& entry : registered) {
                entry.shape->CacheGpuLightData(toyCamera.lightContext());
                if (entry.recipe >= 0) {
                    if (GpuStaticPropRegistry::markVisibleChecked(entry.recipe, 0xFFFFFFFFu, entry.extent) == GpuStaticPropRegistry::StaticSubmitResult::Submitted) continue;
                    GameAdapters::StaticProp::destroyStaticPropByIndex(entry.recipe);
                    entry.recipe = -1;
                }
                if (!batcher.submitMultiShape(entry.shape, entry.population, toyCamera.lightContext(), entry.name, tint)) continue;
                const auto& batch = batcher.getLastBuiltBatch();
                if (std::getenv("MC2_TOY_CAMLOG")) { static int shown = 0; if (shown < 3 && !batch.empty()) { ++shown; const auto& mm = batch[0].modelMatrix; std::printf("[CAMLOG] model_first_of_%zu typeID=%u rowmajor=", batch.size(), batch[0].typeID); for (int k = 0; k < 16; ++k) std::printf("%.5f%s", mm[k], k < 15 ? "," : "\n"); std::fflush(stdout); } }
                (void)GameAdapters::StaticProp::syncStaticProp(entry.shape, batch.data(), batch.size(), &entry.recipe);
                if (entry.recipe >= 0) GpuStaticPropRegistry::setRecipePopulation(entry.recipe, entry.population);
            }
            GpuStaticPropRegistry::flush();
            // The mission's static shadow preparation (Mission::init): the caster set of the registered props and the heights through the shared upload, so the
            // game's bake runs and terrain shadowReady turns on. The shared grid puts vertex i at i * 128 - halfMap with halfMap = side * 64; the patch has its
            // vertices at i * 128 - gHalf, so the field is the patch padded by one vertex on the top and left (edges replicated): side + 1, halfMap + 128 = side * 64 + 64.
            if (!staticBakeFed && frameOne == false && (gStep == 128.f || (gStep == 64.f && gSide == 17)) && !registered.empty()) {   // the 64-step synthetic scenes feed every second vertex: the same 128-step field
                staticBakeFed = true;
                const int sub = gStep == 64.f ? 2 : 1, side = (gSide - 1) / sub + 1, padded = side + 1;
                std::vector<float> field(size_t(padded) * padded);
                for (int j = 0; j < padded; ++j)
                    for (int i = 0; i < padded; ++i)
                        field[size_t(j) * padded + i] = heights[size_t(std::max(j - 1, 0) * sub) * gSide + std::max(i - 1, 0) * sub];
                gos_TerrainLodChunk_UploadHeightFull(field.data(), padded);
                auto& set = mc2shadow::staticCasterSet();
                set.beginRebuild();
                uint32_t handle = 1;
                for (const auto& entry : registered) {
                    if (entry.recipe < 0) continue;
                    mc2shadow::StaticCasterEntry e;
                    e.owner = entry.shape;
                    e.gameHandle = handle++;
                    e.recipeIndex = entry.recipe;
                    e.kind = mc2shadow::CasterKind::TerrainObject;
                    e.objectClass = entry.population == GpuStaticPropPopulation::Tree ? mc2shadow::kObjectClassTree : -1;
                    set.add(e);
                }
                set.endRebuild();
                std::printf("toy_scene static_bake_fed casters=%zu field_side=%d\n", set.entries().size(), padded);
            }
        }
        auto* post = getGosPostProcess();
        post->setMapHalfExtent(options.fogExtent >= 0.f ? options.fogExtent : gHalf);   // the patch is the map: fog and out-of-bounds shading key off its edge
        post->beginScene();
        // Movers are what a mission feeds: the swept searchlight leaves (casters[1..]) only. The preview sphere (casters[0]) is a toy object with
        // no prop BLAS (live_no_blas), the registry props are static (their shadows come from the static bake, a later slice), the mech has its own path.
        mc2_vk_shadow_island_run_movers(&vpRows[0][0], &lightDir.x, casters.data() + 1,
                                       static_cast<unsigned int>(casters.size() - 1), nullptr, 0, 0ull, 0u);
        mc2_vk_shadow_island_submit_frame();
        Mc2TerrainTier1Patch patch{0, 0, gSide - 1, gSide - 1, 1};
        Mc2TerrainTier1Feed terrain{};
        mc2_terrain_tier1_fill_shared_params(&terrain, nullptr);   // lighting, tints, shadows, light pool: the game's producers
        terrain.patches = &patch; terrain.patchCount = 1;
        terrain.mapSide = gSide; terrain.halfMap = gHalf;
        terrain.heightCpu = heights.data(); terrain.heightBytes = size_t(gSide) * gSide * sizeof(float); terrain.heightVersion = 1;
        if (options.deformOn) {
            // Form the crater on the scene clock (smoothstep over --deform-ramp), re-stamping the bake only when the amount moves; each new bake
            // is a new store version, which the island snapshots (vulkan_terrain_island_images.cpp snapshot_visual_height).
            const float t = options.deformRamp > 0.f ? std::clamp(elapsed / options.deformRamp, 0.f, 1.f) : 1.f;
            const float amount = t * t * (3.f - 2.f * t);
            if (amount != deformAmount) {
                deformFine = deformBase;
                mc2deform::Crater c = options.deform;
                c.amount = amount;
                const auto rect = mc2deform::stamp(deformFine.data(), deformSide, -gHalf, gHalf, deformSpacing, c);
                if (!deformFields.setVisualHeight(deformFine.data(), deformSide, nullptr, 0)) {
                    std::fprintf(stderr, "toy_scene FAIL: deform bake rejected (side %d)\n", deformSide); ok = false; break;
                }
                std::printf("toy_scene deform frame=%u amount=%.3f rect=%d,%d..%d,%d version=%llu\n", g_mc2RenderFrame, amount, rect.x0, rect.y0,
                                rect.x1, rect.y1, static_cast<unsigned long long>(deformFields.visualHeightVersion()));
                deformAmount = amount;
            }
            patch.visualMode = 1;   // LOD0 hi-res: the game's near-terrain mode (gos_terrain_lod_chunk_draw.cpp visualMode)
            terrain.visualHeightCpu = deformFields.visualHeight().data();
            terrain.visualHeightBytes = uint64_t(deformSide) * uint64_t(deformSide) * sizeof(float);
            terrain.waterShoreCellsCpu = deformFields.waterShoreCells().data();
            terrain.visualHeightVersion = deformFields.visualHeightVersion();
            terrain.visualSide = deformSide;
            terrain.visualDisplaceFar = 1.f;   // the game's default (MC2_TERRAIN_VISUAL_DISPLACE_FAR): the fine plane fully replaces the coarse one
        }
        if (auto* fields = gos_TerrainFieldStore()) {
            const auto& atlas = fields->colormapAtlas();
            terrain.colormapBytes = atlas.bytes.data(); terrain.colormapByteCount = atlas.bytes.size();
            terrain.colormapWidth = atlas.width; terrain.colormapHeight = atlas.height;
            terrain.colormapVkFormat = atlas.vkFormat; terrain.colormapVersion = atlas.version;
        }
        terrain.atlasTopLeftX = -gHalf; terrain.atlasTopLeftY = gHalf;
        terrain.atlasOneOverWorldUnits = .5f / terrain.halfMap;
        std::memcpy(terrain.worldToClipGL, &vpMc2, sizeof(terrain.worldToClipGL));
        // Shoreline: the swash, wet sand and foam bands follow the shoreline clock; --phase pins it to a step of one swash cycle.
        if (options.phase >= 0 || sceneKind == toy_scene::SceneKind::Shoreline) {
            if (sceneKind == toy_scene::SceneKind::Shoreline) { terrain.shorelineOn = true; terrain.shorelineWaterElev = water.elevation; }
            if (options.phase >= 0) terrain.shorelineTime = waterClock;
            else terrain.shorelineTime = elapsed;
        }
        if (frameOne)
            std::printf("toy_scene shoreline on=%d water_elev=%.2f time=%.3f strength=%.2f foam=%.2f wetRun=%.1f foamRun=%.1f jitter=%.1f\n",
                        terrain.shorelineOn ? 1 : 0, terrain.shorelineWaterElev, terrain.shorelineTime, terrain.shorelineStrength,
                        terrain.shorelineFoamStrength, terrain.shorelineWetRun, terrain.shorelineFoamRun, terrain.shorelineEdgeJitter);
        if (options.debugView != -2) gos_SetTerrainDebugMode(float(options.debugView));
        if (!mc2_vk_terrain_island_run_feed(gW, gH, &terrain)) { std::fprintf(stderr, "toy_scene FAIL: %s (frame %u)\n", "if (!mc2_vk_terrain_island_run_feed(gW, gH, &terrain)", g_mc2RenderFrame); ok = false; break; }
        post->markTerrainDrawn();
        if (!mc2_vk_color_prop_island_run(gW, gH)) { std::fprintf(stderr, "toy_scene FAIL: %s (frame %u)\n", "if (!mc2_vk_color_prop_island_run(gW, gH)", g_mc2RenderFrame); ok = false; break; }
        if (mechSubmitted && !mc2_vk_mech_island_run(gW, gH)) { std::fprintf(stderr, "toy_scene FAIL: %s (frame %u)\n", "if (mechSubmitted && !mc2_vk_mech_island_run(gW, gH)", g_mc2RenderFrame); ok = false; break; }
        if (!water.recipes.empty() && !water.draw(vpMc2, glm::vec3(view.eye[0], view.eye[1], view.eye[2]), lightDir, waterClock)) {
            std::fprintf(stderr, "toy_scene water pass failed\n");
            ok = false;
            break;
        }
        if (options.glow && preset->night) mc2::VkSceneRenderer::renderLegacyGlow();   // the lamps' cone glow (additive light shafts)
        if (options.glow && preset->night && g_mc2RenderFrame == unsigned(options.captureAt)) {
            size_t queued = 0, flushed = 0;
            mc2_cone_glow::LastFlush(queued, flushed);
            std::printf("toy_scene cone glow: queued_tris=%zu flushed_tris=%zu turn=%ld clock_turn=%d\n", queued, flushed, turn, int(mc2::render_view::clock().turn));
        }
        if (!fxShots.empty()) {   // beams after the world passes, before the scene closes (gamecam order)
            auto& clock = mc2::render_view::stagingClock();
            clock.frame = g_mc2RenderFrame;
            clock.scenarioTime = elapsed;
            toy_fx::EffectView fxView;
            fxView.cameraOrigin = &toyCamera.originM(); fxView.cameraToClip = &toyCamera.toClipM();
            fxView.fogColor = 0xff000000u | (unsigned(preset->sun[0] * .5f) << 16) | (unsigned(preset->sun[1] * .5f) << 8) | unsigned(preset->sun[2] * .5f);
            mc2ToRender(fxView.right, mc2::math::localRightInWorld(toyCamera.originM()));
            mc2ToRender(fxView.up, mc2::math::localUpInWorld(toyCamera.originM()));
            fxView.worldToClip = gos_GetTerrainMVPMat4();
            fxView.width = post->getWidth(); fxView.height = post->getHeight();
            if (frameOne || g_mc2RenderFrame == unsigned(options.captureAt)) {   // the placement check: the orbit target must land on the screen centre
                const glm::vec4 focus(-camera.target[0], camera.target[2], camera.target[1], 1.f);   // render space
                const glm::vec4 a = toyCamera.worldToClipM() * focus, b = focus * toyCamera.worldToClipM();
                std::printf("toy_scene fx camera focus clip(col)=%.3f,%.3f,%.3f,%.3f clip(row)=%.3f,%.3f,%.3f,%.3f\n", a.x, a.y, a.z, a.w, b.x, b.y, b.z, b.w);
            }
            toy_fx::drawFrame(fxShots, elapsed, options.beamsOnly ? nullptr : &fxView);
        }
        mc2_color_prop_island_end_frame();
        post->endScene();
        GuiRuntime::Render();
        present.setCaptureFrame(g_mc2RenderFrame, 0);
        if (!present.presentFrame(gW, gH, screenshot != nullptr)) { std::fprintf(stderr, "toy_scene FAIL: %s (frame %u)\n", "if (!present.presentFrame(gW, gH, screenshot != nullptr)", g_mc2RenderFrame); ok = false; break; }
        if (options.sequence > 0 && !options.capture.empty() && g_mc2RenderFrame >= unsigned(options.captureAt) &&
            g_mc2RenderFrame < unsigned(options.captureAt + options.sequence)) {
            const int k = int(g_mc2RenderFrame) - options.captureAt;
            char suffix[24]; std::snprintf(suffix, sizeof(suffix), "_%04d.png", k);
            std::string name = options.capture;
            if (name.size() > 4 && name.compare(name.size() - 4, 4, ".png") == 0) name.resize(name.size() - 4);
            const bool saved = writePngFromPpm(options.screenshot, name + suffix);
            std::printf("toy_scene sequence frame=%d scene_clock=%.3f %s\n", k, elapsed, saved ? "saved" : "MISSING");
        }
        if (g_mc2RenderFrame == 1) {
            std::printf("toy_scene startup_scene_ms=%.3f scene_ready=true device_ms=%.0f assets_ms=%.0f\n", msSince(start), deviceMs, assetsMs);
            std::fflush(stdout);
        }
        if (g_mc2RenderFrame == static_cast<uint32_t>(options.captureAt)) {
            captureFrameReached = true;
            std::printf("toy_scene captured_frame_ms=%.3f frame=%u scene_clock=%.3f\n", msSince(start), g_mc2RenderFrame, elapsed);
            std::fflush(stdout);
        }
        if (options.frames && g_mc2RenderFrame >= static_cast<uint32_t>(options.frames)) running = false;
    }
    lamps.release();
    context.waitIdle("toy shutdown");
    batcher.onMapUnload();
    mechBatcher.onMapUnload();
    atlas.reset();
    for (auto& prop : props) prop.release();
    if (atlasTexture != 0xffffffffu) mc2::textures::release(atlasTexture);
    mesh.reset();
    toy_fx::shutdownEffects();
    gos_terrain_lighting::mission_shutdown();
    GuiRuntime::Shutdown();
    gos_DestroyRenderer();
    gos::host::shutdownVulkanBackend();
    graphics::destroy_window(window);
    SDL_Quit();
    bool wrote = toy_scene::screenshotProvesThisRun(screenshot != nullptr, screenshot && std::filesystem::exists(screenshot), captureFrameReached);
    if (!wrote && screenshot) std::fprintf(stderr, "toy_scene FAIL: screenshot %s not produced by this run (capture frame %d %s)\n", screenshot, options.captureAt, captureFrameReached ? "reached" : "NOT reached");
    if (wrote && !options.capture.empty()) {
        wrote = writePngFromPpm(options.screenshot, options.capture);
        std::error_code ignored;
        std::filesystem::remove(options.screenshot, ignored);
        std::printf("toy_scene capture=%s %s preset=%s camera=%s\n", options.capture.c_str(), wrote ? "written" : "FAILED",
                    options.preset.c_str(), options.camera.c_str());
    }
    return ok && wrote ? 0 : 1;
}
