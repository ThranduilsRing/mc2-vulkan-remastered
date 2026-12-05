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
#include <memory>
#include <optional>

extern void gos_CreateRenderer(graphics::RenderWindowHandle, int, int);
extern void gos_DestroyRenderer();
extern void gos_SetPropLightContract(const float*, const float*, float, const float*);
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

constexpr int kPatchSide = 5;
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

// Only mesh construction is local: the batcher owns materials and GPU uploads.
std::unique_ptr<TG_TypeMultiShape> makeMesh(bool plane) {
    auto mesh = std::make_unique<TG_TypeMultiShape>();
    mesh->AllocateImportedShapes(1);
    std::vector<TG_TypeVertex> vertices;
    std::vector<TG_TypeTriangle> triangles;
    const int rows = plane ? 1 : 32, cols = plane ? 1 : 64;
    for (int y = 0; y <= rows; ++y) for (int x = 0; x <= cols; ++x) {
        const float u = float(x) / cols, v = float(y) / rows;
        const float theta = u * 6.28318530718f, phi = v * 3.14159265359f;
        glm::vec3 n = plane ? glm::vec3(0, 1, 0) :
            glm::vec3(std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta));
        glm::vec3 p = plane ? glm::vec3((u - .5f) * 80, 0, (.5f - v) * 80) :
            n * 20.0f + glm::vec3(0, 20, 0);
        vertices.push_back({p, n, 0xffffffffu});
    }
    for (int y = 0; y < rows; ++y) for (int x = 0; x < cols; ++x) {
        const uint32_t a = y * (cols + 1) + x, b = a + cols + 1;
        const uint32_t indices[6] = {a, a + 1, b, a + 1, b + 1, b};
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
}

int main(int argc, char** argv) {
    const auto start = std::chrono::steady_clock::now();
    bool headless = false;
    int frames = 0;
    const char* screenshot = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--headless")) headless = true;
        else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) {
            char* end = nullptr;
            const long count = std::strtol(argv[++i], &end, 10);
            if (*end || count < 1 || count > 10000) return 2;
            frames = int(count);
        } else if (!std::strcmp(argv[i], "--screenshot") && i + 1 < argc) screenshot = argv[++i];
        else { std::fprintf(stderr, "Usage: mc2_toy_scene [--headless --frames N --screenshot file.ppm]\n"); return 2; }
    }
    if (headless && !frames) return 2;
    std::optional<mc2::gate::ScopedOverride<"MC2_WINDOW_OFFSCREEN">> offscreen;
    std::optional<mc2::gate::ScopedOverride<"MC2_NO_CURSOR_GRAB">> noCursor;
    std::optional<mc2::gate::ScopedOverride<"MC2_VK_PRESENT_DUMP_PPM">> dumpPath;
    std::optional<mc2::gate::ScopedOverride<"MC2_VK_PRESENT_DUMP_FRAME">> dumpFrame;
    if (headless) {
        offscreen.emplace("1");
        noCursor.emplace("1");
    }
    const auto captureFrame = std::to_string(frames > 0 ? std::min(frames, 3) : 3);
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
    visualTuning_applyProfile("toy_scene");
    context.beginFrame();
    StockArchives archives;
    PatchHeights heights{};
    float heightDatum = 0;
    const bool stockTerrain = loadTerrainPatch(heights, heightDatum);
    PatchWater water;
    if (stockTerrain) water.load(heights, heightDatum);
    std::printf("toy_scene terrain=%s\n", stockTerrain ? "mc2_01" : "flat preview");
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
    TG_TypeMultiShape pineType;
    std::unique_ptr<TG_MultiShape> pine;
    std::vector<DWORD> pineTextures;
    if (pineType.LoadBinaryCopy("data/tgl/pine1.tgl") == 0) {
        for (DWORD i = 0; i < pineType.GetNumTextures(); ++i) {
            char name[256]{};
            if (pineType.GetTextureName(i, name, sizeof(name)) != 0) continue;
            const auto path = (std::filesystem::path("data/tgl/128") / name).generic_string();
            const auto handle = mc2::textures::load(path.c_str(), gos_Texture_Alpha, gosHint_DontShrink);
            pineType.SetTextureHandle(i, handle);
            if (handle != 0xffffffffu) pineTextures.push_back(handle);
        }
        pine.reset(pineType.CreateFrom());
    }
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
    for (const auto* root : {"data", "mods"}) {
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
    toy_scene::OrbitCamera camera;
    camera.target = {{0, 20, 0}};
    if (atlas || pine) camera.distance = 160.f;
    std::array<float, 3> sun{{-.4f, .3f, .8f}};
    bool running = true, ok = true;
    while (running) {
        const auto elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
        }
        if (!running) break;
        if (headless && std::chrono::steady_clock::now() - start > std::chrono::seconds(30)) { ok = false; break; }
        ++g_mc2RenderFrame;
        ++turn;
        GuiRuntime::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(340, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Toy Scene - production material");
        rebuild |= ImGui::Checkbox("Plane preset", &plane);
        ImGui::SliderAngle("Orbit yaw", &camera.yaw);
        ImGui::SliderFloat("Elevation", &camera.elevation, 1, 89.9f);
        ImGui::SliderFloat("Distance", &camera.distance, 30, 300);
        ImGui::SliderFloat3("Sun direction", sun.data(), -1, 1);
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
        ImGui::TextUnformatted(pine ? "Prop: pine1" : "Prop: unavailable");
        ImGui::TextUnformatted(water.recipes.empty() ? "Water: unavailable" : "Water: mc2_01 shoreline");
        ImGui::End();
        if (rebuild) {
            context.waitIdle("toy material update");
            batcher.onMapUnload();
            mesh = makeMesh(plane);
            params.albedoPath = albedo; params.normalPath = normal; params.ormPath = orm;
            batcher.registerMultiShape(mesh.get(), true, &material);
            if (pine) batcher.registerMultiShape(&pineType, false, nullptr, true);
            batcher.finalizeGeometry();
            casters.assign(1, {});
            auto& preview = casters.front();
            for (int i = 0; i < 4; ++i) preview.modelMatrix[i * 5] = 1;
            preview.actorTint = mc2::prop_light::kNeutral | 0xffffu;
            if (pine) {
                glm::vec3 position(46, 0, 0);
                glm::quat rotation(1, 0, 0, 0);
                pine->TransformMultiShape_HierarchyOnly(&position, &rotation);
                for (int i = 0; i < pine->GetNumShapes(); ++i) {
                    const auto* leaf = pine->GetShapeRec(i);
                    GpuStaticPropInstance instance{};
                    if (leaf->node && pineType.GetTypeNode(i)->GetNodeType() == SHAPE_NODE &&
                        batcher.buildRecipeFromShape(leaf->node.get(), leaf->shapeToWorld, 0, 0, 0, &instance))
                        casters.push_back(instance);
                }
            }
            rebuild = false;
        }
        const auto view = camera.view();
        const glm::vec3 eye(-view.eye[0], view.eye[2], view.eye[1]);
        const glm::vec3 target(-camera.target[0], camera.target[2], camera.target[1]);
        const auto projection = glm::perspectiveRH_ZO(glm::radians(45.0f), 1280.f / 720.f, 1000.f, 1.f);
        const glm::vec3 up(-view.up[0], view.up[2], view.up[1]);
        const auto vp = projection * glm::lookAtRH(eye, target, up);
        const auto vpRows = glm::transpose(vp);
        const glm::vec3 requestedSun(sun[0], sun[1], sun[2]);
        const auto lightDir = glm::dot(requestedSun, requestedSun) > 0.0001f
            ? glm::normalize(requestedSun) : glm::vec3(0, 0, 1);
        const std::array<float, 3> ambient{{.18f, .2f, .25f}};
        auto lighting = visualTuning_environment().lighting;
        lighting.ambientColor = ambient;
        std::copy_n(&lightDir.x, 3, lighting.effectiveDirection.begin());
        lighting.sunZ = std::max(0.f, lightDir.z);
        visualTuning_setMissionLighting(lighting);
        gos_SetWorldToClipGL(glm::transpose(vp));
        gos_SetTerrainCameraPos(view.eye[0], view.eye[1], view.eye[2]);
        if (auto* packets = RenderCore::framePackets().begin(g_mc2RenderFrame)) {
            RenderCore::ViewPacket packet;
            packet.id = RenderCore::kMainSceneViewId;
            packet.frame = g_mc2RenderFrame;
            packet.viewport[2] = 1280;
            packet.viewport[3] = 720;
            std::memcpy(packet.uniforms.worldToClipGL, &vp, sizeof(vp));
            packet.uniforms.cameraWorldPos[0] = eye.x;
            packet.uniforms.cameraWorldPos[1] = eye.y;
            packet.uniforms.cameraWorldPos[2] = eye.z;
            packets->addView(packet);
            RenderCore::framePackets().publish();
        }
        const float light[3] = {1, .95f, .88f};
        gos_SetPropLightContract(light, ambient.data(), 0, &lightDir.x);
        for (const auto& instance : casters) batcher.submitCachedInstance(instance);
        bool mechSubmitted = false;
        if (atlas) {
            const auto frame = static_cast<long>(elapsed * atlasWalk.GetFrameRate()) % atlasWalk.GetNumFrames();
            atlas->SetFrameNum(static_cast<float>(frame));
            glm::vec3 position(-35, 0, 0);
            glm::quat rotation(1, 0, 0, 0);
            atlas->TransformMultiShape_HierarchyOnly(&position, &rotation);
            GpuMechSubmitDesc mech{};
            mech.mechShape = atlas.get();
            mech.slot0TexHandle = atlasTexture;
            mechSubmitted = mechBatcher.submitActor(mech);
            mechBatcher.flush();
        }
        auto* post = getGosPostProcess();
        post->beginScene();
        mc2_vk_shadow_island_run_movers(&vpRows[0][0], &lightDir.x, casters.data(),
                                       static_cast<unsigned int>(casters.size()));
        mc2_vk_shadow_island_submit_frame();
        const uint8_t color[4] = {100, 105, 110, 255};
        const Mc2TerrainTier1Patch patch{0, 0, kPatchSide - 1, kPatchSide - 1, 1};
        Mc2TerrainTier1Feed terrain{};
        terrain.patches = &patch; terrain.patchCount = 1;
        terrain.mapSide = kPatchSide; terrain.halfMap = kHalfMap;
        terrain.heightCpu = heights.data(); terrain.heightBytes = sizeof(heights); terrain.heightVersion = 1;
        terrain.colormapBytes = color; terrain.colormapByteCount = sizeof(color);
        terrain.colormapWidth = terrain.colormapHeight = 1; terrain.colormapVkFormat = 37; terrain.colormapVersion = 1;
        terrain.atlasTopLeftX = -kHalfMap; terrain.atlasTopLeftY = kHalfMap;
        terrain.atlasOneOverWorldUnits = .5f / terrain.halfMap;
        terrain.lightingEnabled = 1; terrain.ambientFloor = .2f; terrain.ambientDayGate = 1;
        terrain.shadowsEnabled = 1;
        std::copy_n(&lightDir.x, 3, terrain.terrainLightDir);
        std::copy_n(view.eye.data(), 3, terrain.cameraPosMC2);
        std::fill_n(terrain.missionFlatLight, 3, 1.f);
        std::memcpy(terrain.worldToClipGL, &vp, sizeof(terrain.worldToClipGL));
        if (!mc2_vk_terrain_island_run_feed(1280, 720, &terrain)) { ok = false; break; }
        post->markTerrainDrawn();
        if (!mc2_vk_color_prop_island_run(1280, 720)) { ok = false; break; }
        if (mechSubmitted && !mc2_vk_mech_island_run(1280, 720)) { ok = false; break; }
        if (!water.recipes.empty() && !water.draw(vp, eye, lightDir, elapsed)) {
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
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            std::printf("toy_scene startup_scene_ms=%.3f scene_ready=true\n", ms); std::fflush(stdout);
        }
        if (frames && g_mc2RenderFrame >= static_cast<uint32_t>(frames)) running = false;
    }
    context.waitIdle("toy shutdown");
    batcher.onMapUnload();
    mechBatcher.onMapUnload();
    atlas.reset();
    pine.reset();
    for (const auto handle : pineTextures) mc2::textures::release(handle);
    if (atlasTexture != 0xffffffffu) mc2::textures::release(atlasTexture);
    mesh.reset();
    GuiRuntime::Shutdown();
    gos_DestroyRenderer();
    gos::host::shutdownVulkanBackend();
    graphics::destroy_window(window);
    SDL_Quit();
    return ok && (!screenshot || std::filesystem::exists(screenshot)) ? 0 : 1;
}
