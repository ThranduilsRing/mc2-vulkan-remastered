// In-game tune mode (owner 11-29): Ctrl+Shift+T shrinks the 3D view into a central viewport, docks the shader tunable
// panels left and right and runs a statistics strip across the top. No floating windows. Edits go through the visual
// tuning profile (visualTuning_setLive) so they drive the live renderer next frame and Save writes the same
// data/visual_tuning.json the mission load reads. The Shaders tab recompiles the water and terrain GLSL from disk
// (button, or automatically on file change) and swaps the live pipelines (mc2vk::infra::requestModuleReload).
// Off by default; while off this file draws nothing and changes nothing.
#include "TuneMode.h"
#include "GraphicsOptionsWindow_internal.h"
#include "../GameOS/gameos/tune_mode_state.h"
#include "../GameOS/gameos/visual_tuning_profile.h"
#include "../GameOS/gameos/vk_gpu_profile.h"
#include "../GameOS/gameos/vk_render_infra.h"
#include "../GameOS/gameos/gos_frame_pass_stats.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace TuneMode {
namespace {

// ---- panels: profile rows (saved) and live rows (renderer state the profile does not carry) ----
enum class RowKind { Slider, Color };
struct Row { const char* label; const char* key; float lo, hi; RowKind kind = RowKind::Slider; };
struct LiveRow { const char* label; std::function<float()> get; std::function<void(float)> set; float lo, hi; };
struct Panel { const char* name; std::vector<Row> rows; std::vector<LiveRow> live; std::string status; };

std::vector<std::string> keysOf(const Panel& p) {
    std::vector<std::string> keys;
    for (const auto& r : p.rows) {
        if (r.kind == RowKind::Color) for (const char* c : {"R", "G", "B"}) keys.push_back(std::string(r.key) + c);
        else keys.push_back(r.key);
    }
    return keys;
}

std::vector<Panel>& leftPanels() {
    static std::vector<Panel> p = {
        {"Water", {
            {"Shore band strength", "shoreStrength", 0, 2}, {"Shore wet run (wu)", "shoreWetRun", 0.5f, 64},
            {"Shore foam run (wu)", "shoreFoamRun", 0.5f, 32}, {"Shore edge jitter", "shoreEdgeJitter", 0, 32},
            {"Swash speed", "shoreSwashSpeed", 0, 4}, {"Swash front (wu)", "shoreSwashFront", 0, 64},
            {"Swash front swing (wu)", "shoreSwashAmp", 0, 64}, {"Swash pulse width (wu)", "shoreSwashPulse", 0.5f, 64},
            {"Sand swash run (wu)", "shoreSwashRun", 0, 64}, {"Sand swash swing (wu)", "shoreSwashRunAmp", 0, 32},
            {"Shore foam strength (0=off)", "shoreFoamStrength", 0, 2}, {"Foam waterline gain", "shoreFoamLine", 0, 2},
            {"Foam wash gain", "shoreFoamWash", 0, 1},
            {"Deep colour", "waterDeepColor", 0, 1, RowKind::Color}, {"Shallow colour", "waterShallowColor", 0, 1, RowKind::Color},
            {"Absorption density", "waterAbsorption", 0, 0.2f}, {"Max alpha", "waterMaxAlpha", 0, 1},
            {"Ripple gain", "waterRippleGain", 0, 2}, {"Wave breakup", "waterWaveBreakup", 0, 1},
            {"Glint gain", "waterGlintGain", 0, 2}, {"Glint warm", "waterGlintWarm", 0, 2},
            {"Sky tint strength", "waterSkyTintStrength", 0, 1}, {"Sky tint colour", "waterSkyTintColor", 0, 1, RowKind::Color},
            {"Reflections (0-2)", "waterReflections", 0, 2}, {"Cloud shadow on water", "cloudWaterScale", 0, 1}},
         {{"Reflection strength", [] { return gos_GetWaterReflStrength(); }, [](float v) { gos_SetWaterReflStrength(v); }, 0, 3},
          {"RT reflection strength", [] { return gos_GetWaterRtStrength(); }, [](float v) { gos_SetWaterRtStrength(v); }, 0, 2},
          {"Debug view (0=final)", [] { return static_cast<float>(gos_GetWaterFsDebugMode()); },
           [](float v) { gos_SetWaterFsDebugMode(static_cast<int>(v)); }, 0, 8}}, {}},
        {"Terrain", {
            {"Detail normal flat period", "terrainNormalFlatPeriod", 16, 4096}, {"Detail normal flat strength", "terrainNormalFlatStrength", 0, 4},
            {"Detail normal slope period", "terrainNormalSlopePeriod", 16, 4096}, {"Detail normal slope strength", "terrainNormalSlopeStrength", 0, 4},
            {"Detail normal cliff period", "terrainNormalCliffPeriod", 16, 4096}, {"Detail normal cliff strength", "terrainNormalCliffStrength", 0, 4},
            {"Detail normal cement period", "terrainNormalCementPeriod", 16, 4096}, {"Detail normal cement strength", "terrainNormalCementStrength", 0, 4},
            {"Ground AO shape", "terrainGroundAoShape", 0, 4}, {"Ground AO material", "terrainGroundAoMaterial", 0, 4},
            {"Ground AO source", "terrainGroundAoSource", 0, 1}, {"Wet strip run (wu)", "shoreWetRun", 0.5f, 64},
            {"Grass G-R lo", "terrainClassGrassGmRLo", -1, 1}, {"Grass G-R hi", "terrainClassGrassGmRHi", -1, 1},
            {"Grass bright lo", "terrainClassGrassBrLo", 0, 1}, {"Grass bright hi", "terrainClassGrassBrHi", 0, 1},
            {"Dirt R-G lo", "terrainClassDirtRmGLo", -1, 1}, {"Dirt R-G hi", "terrainClassDirtRmGHi", -1, 1},
            {"Dirt bright lo", "terrainClassDirtBrLo", 0, 1}, {"Dirt bright hi", "terrainClassDirtBrHi", 0, 1},
            {"Normal boost rock", "terrainMatBoostRock", 0, 4}, {"Normal boost grass", "terrainMatBoostGrass", 0, 4},
            {"Normal boost dirt", "terrainMatBoostDirt", 0, 4}, {"Normal boost concrete", "terrainMatBoostConcrete", 0, 4},
            {"Tiling rock", "terrainMatTilingRock", 0.05f, 16}, {"Tiling grass", "terrainMatTilingGrass", 0.05f, 16},
            {"Tiling dirt", "terrainMatTilingDirt", 0.05f, 16}, {"Tiling concrete", "terrainMatTilingConcrete", 0.05f, 16},
            {"Tiling snow", "terrainMatTilingSnow", 0.05f, 16}, {"Tint strength scale", "terrainTintStrengthScale", 0, 4}},
         {{"Normals from height", [] { return gos_GetTerrainNormalsFromHeightStrength(); },
           [](float v) { gos_SetTerrainNormalsFromHeightStrength(v); }, 0, 4}}, {}},
    };
    return p;
}

Panel impactPanel() {
    Panel p{"Impact craters / effects", {}, {}, {}};
    auto add = [&](std::string_view label, float tune_mode::ImpactLook::*field, float lo, float hi) {
        p.live.push_back({label.data(), [field] { return tune_mode::impactLook().*field; },
            [field](float v) { tune_mode::impactLook().*field = v; }, lo, hi});
    };
    using L = tune_mode::ImpactLook;
    add("Bowl depth / radius", &L::depth, 0, .5f); add("Raised rim / radius", &L::rim, 0, .2f);
    add("Rim scallop", &L::scallop, 0, .15f); add("Ejecta reach", &L::ejecta, 1.2f, 3);
    add("Crater parallax", &L::parallax, 0, 2); add("Crater normal", &L::normal, 0, 2);
    add("Crater soot", &L::soot, 0, 1); add("Ejecta rubble", &L::rubble, 0, .6f);
    add("Impact flash", &L::flash, 0, 12); add("Impact plasma", &L::plasma, 0, 12);
    add("Impact smoke", &L::smoke, 0, 3); add("Impact sparks", &L::sparks, 0, 12);
    add("Shock cell frequency", &L::cellFrequency, 1, 30); add("Shock cell damping", &L::cellDamping, 0, 2);
    add("Shock cell width", &L::cellWidth, .01f, .2f); add("Impact duration (s)", &L::duration, .1f, 3);
    add("AC crater radius", &L::acRadius, .1f, .65f); add("PPC crater radius", &L::ppcRadius, .1f, .65f);
    add("LRM crater radius", &L::lrmRadius, .05f, .3f); add("LRM cluster spread", &L::spread, .1f, .65f);
    auto group = [&](std::string_view label, float* values, float hi) {
        for (int i = 0; i < 4; ++i) {
            // Own labels: live rows retain them across frames.
            static std::deque<std::string> labels;
            labels.push_back(std::string(label) + " " + std::to_string(i));
            float* value = values + i;
            p.live.push_back({labels.back().c_str(), [value] { return *value; }, [value](float v) { *value = v; }, .001f, hi});
        }
    };
    auto& look = tune_mode::impactLook();
    group("Jet radius/flare/bulge/min", look.jet, 1);
    group("Cone base/angle/damping/phase", look.cone, 2);
    group("Phase speed/expand/diamond/cool", look.motion, 10);
    group("Fire R/G/B/plasma minor", look.warm, 4);
    group("Compression R/G/B/plasma green", look.compression, 12);
    group("Fire rise/shape/decay/min", look.fire, 8);
    group("Dust rise/noise XY/noise Z/decay", look.dust, 8);
    group("Sparks count/sharpness/speed/ring", look.spark, 100);
    group("Sparks R/G/B/axial falloff", look.sparkColor, 12);
    group("Rim hi/lo/rubble noise/ray gain", look.geology, 16);
    group("Ejecta rays frequency/offset/floor/gain", look.rays, 20);
    return p;
}

std::vector<Panel>& rightPanels() {
    static std::vector<Panel> p = {
        impactPanel(),
        {"Lighting", {
            {"Exposure", "exposure", 0, 4}, {"Unit ambient", "unitAmbientScale", 0, 2},
            // Sun keys (-1000 = absent: the mission's own sun). Colour bytes are the intensity.
            {"Sun pitch (deg)", "sunPitch", 26, 90}, {"Sun yaw (deg)", "sunYaw", -360, 360},
            {"Sun red (0-255)", "sunColorR", 0, 255}, {"Sun green (0-255)", "sunColorG", 0, 255},
            {"Sun blue (0-255)", "sunColorB", 0, 255}, {"Sun ambient scale", "sunAmbientScale", 0, 2},
            {"Building spill", "buildingSpillIntensityScale", 0, 2}, {"Prop IBL strength", "staticPropIblStrength", 0, 3},
            {"Mech specular", "mechSpecularStrength", 0, 1}, {"VFX brightness", "vfxBrightness", 0, 4},
            {"VFX additive", "vfxAdditiveBrightness", 0, 4}, {"VFX lit strength", "vfxLitStrength", 0, 1}}, {}, {}},
        {"Shadows", {
            {"Shadow softness", "shadowSoftness", 0, 8}, {"Mover shadow sharpness", "moverShadowSharpness", 0, 3},
            {"Cloud shadow strength", "cloudStrength", 0, 1}, {"Cloud coverage", "cloudCoverage", 0, 1},
            {"Cloud softness", "cloudSoftness", 0, 1}}, {}, {}},
        {"Fog", {
            {"Atmosphere density", "atmoDensity", 0, 4}, {"Height falloff", "atmoHeightFalloff", 0, 0.01f},
            {"Sun scatter", "atmoSunScatter", 0, 4}, {"Anisotropy", "atmoAnisotropy", 0, 0.95f},
            {"Valley fog thickness", "valleyFogThickness", 0, 2000}, {"Valley fog sigma", "valleyFogSigma", 0, 1},
            {"Valley fog coverage", "valleyFogCoverage", 0, 2}, {"Valley fog colour", "valleyFogColor", 0, 1.2f, RowKind::Color}}, {}, {}},
        {"Post", {
            {"Grade", "grade", 0, 2, RowKind::Color}, {"Grade shadows", "gradeShadows", 0, 2, RowKind::Color},
            {"Grade highlights", "gradeHighlights", 0, 2, RowKind::Color}, {"Top warmth", "topWarmth", 0, 2, RowKind::Color},
            {"Top warmth strength", "topWarmthStrength", 0, 1}, {"Vignette", "vignette", 0, 1}}, {}, {}},
    };
    return p;
}

// Live rows have no profile default: Revert/Reset return them to the value they had when tune mode first showed them.
std::map<std::string, float>& liveBase() { static std::map<std::string, float> m; return m; }

void drawPanel(Panel& p) {
    ImGui::PushID(p.name);
    const auto keys = keysOf(p);
    if (ImGui::Button("Save mission")) p.status = visualTuning_saveKeys(keys, false) ? "saved to mission" : "save refused (profile not editable?)";
    ImGui::SameLine();
    if (ImGui::Button("Save defaults")) p.status = visualTuning_saveKeys(keys, true) ? "saved to defaults" : "save refused (profile not editable?)";
    ImGui::SameLine();
    const bool revert = ImGui::Button("Revert");
    ImGui::SameLine();
    const bool reset = ImGui::Button("Reset");
    if (revert || reset) {
        for (const auto& k : keys)
            if (auto v = reset ? visualTuning_defaultValue(k) : visualTuning_savedValue(k)) visualTuning_setLive(k, *v);
        for (auto& r : p.live)
            if (auto it = liveBase().find(r.label); it != liveBase().end()) { const auto& [label, base] = *it; r.set(base); }
        p.status = reset ? "reset to engine defaults" : "reverted to profile";
    }
    if (!p.status.empty()) ImGui::TextDisabled("%s", p.status.c_str());
    ImGui::Separator();
    ImGui::PushItemWidth(-ImGui::GetContentRegionAvail().x * 0.42f);
    for (const auto& r : p.rows) {
        if (r.kind == RowKind::Color) {
            float rgb[3];
            int c = 0;
            for (const char* ch : {"R", "G", "B"}) rgb[c++] = visualTuning_value(std::string(r.key) + ch).value_or(0.f);
            if (ImGui::ColorEdit3(r.label, rgb, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoPicker)) {
                c = 0;
                for (const char* ch : {"R", "G", "B"}) { visualTuning_setLive(std::string(r.key) + ch, std::clamp(rgb[c], r.lo, r.hi)); ++c; }
            }
            continue;
        }
        float v = visualTuning_value(r.key).value_or(0.f);
        if (ImGui::SliderFloat(r.label, &v, r.lo, r.hi, "%.4g")) visualTuning_setLive(r.key, v);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", r.key);
    }
    if (!p.live.empty()) {
        ImGui::SeparatorText("Live only (not stored in the profile)");
        for (auto& r : p.live) {
            float v = r.get();
            liveBase().try_emplace(r.label, v);
            if (ImGui::SliderFloat(r.label, &v, r.lo, r.hi, "%.4g")) r.set(v);
        }
    }
    ImGui::PopItemWidth();
    ImGui::PopID();
}

// ---- shader hot reload ----
struct Variant { const char* spv; const char* src; std::vector<const char*> defines; };
struct ShaderGroup { const char* name; std::vector<Variant> variants; long long stamp = 0; std::string status = "idle"; };

std::vector<ShaderGroup>& shaderGroups() {
    static std::vector<ShaderGroup> g = {
        {"Water", {
            {"water_geom.vert.spv", "water_geom.vert", {}},
            {"water_geom.frag.spv", "water_geom.frag", {}},
            {"water_geom_early.frag.spv", "water_geom.frag", {"-DWATER_EARLY_TESTS=1"}},
            {"water_geom_rt.frag.spv", "water_geom.frag", {"-DMC2_RT_SUN_SHADOWS=1", "-DMC2_SUN_TLAS_SET=2"}},
            {"water_geom_early_rt.frag.spv", "water_geom.frag", {"-DWATER_EARLY_TESTS=1", "-DMC2_RT_SUN_SHADOWS=1", "-DMC2_SUN_TLAS_SET=2"}},
            {"shoreline.vert.spv", "shoreline.vert", {}},
            {"shoreline.frag.spv", "shoreline.frag", {}},
            {"water_reflection_mask.comp.spv", "water_reflection_mask.comp", {}}}},
        {"Terrain", {
            {"terrain_tier1.vert.spv", "terrain_tier1.vert", {}},
            {"terrain_tier1.frag.spv", "terrain_tier1.frag", {}},
            {"terrain_tier1_skirt.vert.spv", "terrain_tier1_skirt.vert", {}},
            {"terrain_tier1_skirt.frag.spv", "terrain_tier1.frag", {}},
            {"terrain_tier1_rt.frag.spv", "terrain_tier1.frag", {"-DMC2_RT_SUN_SHADOWS=1"}},
            {"terrain_overlay_tier1.vert.spv", "terrain_overlay_tier1.vert", {}},
            {"terrain_overlay_tier1.frag.spv", "terrain_overlay_tier1.frag", {}},
            {"terrain_overlay_tier1_rt.frag.spv", "terrain_overlay_tier1.frag", {"-DMC2_RT_SUN_SHADOWS=1", "-DMC2_SUN_TLAS_SET=2"}},
            {"terrain_decal_tier1.vert.spv", "terrain_decal_tier1.vert", {}},
            {"terrain_decal_tier1.frag.spv", "terrain_decal_tier1.frag", {}},
            {"terrain_decal_tier1_rt.frag.spv", "terrain_decal_tier1.frag", {"-DMC2_RT_SUN_SHADOWS=1", "-DMC2_SUN_TLAS_SET=2"}}}},
    };
    return g;
}

char s_srcDir[260] = "shaders/vulkan";   // the install ships the GLSL next to its SPIR-V
bool s_autoReload = true;

std::vector<uint32_t> readWords(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto size = static_cast<size_t>(in.tellg());
    if (size < 20 || size % 4) return {};
    std::vector<uint32_t> words(size / 4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(size));
    return in && words[0] == 0x07230203u ? words : std::vector<uint32_t>{};
}

// The resource interface pipeline layouts are built against: (set, binding) of every decorated variable and the
// push-constant block count. A candidate that moves any of these would not fit the live layout, so it is refused.
std::vector<uint64_t> abiOf(const std::vector<uint32_t>& w) {
    std::map<uint32_t, uint32_t> set, binding;
    uint64_t pushConstants = 0;
    for (size_t i = 5; i < w.size();) {
        const uint32_t op = w[i] & 0xFFFFu, len = w[i] >> 16;
        if (len == 0 || i + len > w.size()) break;
        if (op == 71 && len >= 4) {                      // OpDecorate target DescriptorSet(34) / Binding(33)
            if (w[i + 2] == 34) set[w[i + 1]] = w[i + 3];
            else if (w[i + 2] == 33) binding[w[i + 1]] = w[i + 3];
        } else if (op == 59 && len >= 4 && w[i + 3] == 9) {   // OpVariable ... PushConstant
            ++pushConstants;
        }
        i += len;
    }
    std::vector<uint64_t> abi;
    for (const auto& [id, s] : set)
        if (auto b = binding.find(id); b != binding.end()) { const auto& [bid, bind] = *b; abi.push_back((static_cast<uint64_t>(s) << 32) | bind); }
    std::sort(abi.begin(), abi.end());
    abi.push_back(~0ull - pushConstants);
    return abi;
}

std::string glslangPath() { return "glslangValidator.exe"; }   // the Vulkan SDK installer puts its Bin on PATH

// One glslang compile, output to `out`; returns "" on success, else the compiler log.
std::string compile(std::string_view tool, const std::filesystem::path& src, const std::vector<const char*>& defines,
                    const std::filesystem::path& out) {
#ifdef _WIN32
    const auto log = out.string() + ".log";
    std::string cmd = "\"" + std::string(tool) + "\" -V --target-env vulkan1.2";
    for (const char* d : defines) cmd += std::string(" ") + d;
    cmd += " \"" + src.string() + "\" -o \"" + out.string() + "\"";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE logFile = CreateFileA(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE nul = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = logFile; si.hStdError = logFile; si.hStdInput = nul;
    PROCESS_INFORMATION pi{};
    // background-launch: the SDK shader compiler, std handles redirected (no console window, no conhost per child).
    const BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                   nullptr, nullptr, &si, &pi);
    DWORD code = 1;
    if (ok) {
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    if (logFile != INVALID_HANDLE_VALUE) CloseHandle(logFile);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    std::string text;
    { std::ifstream in(log); text.assign(std::istreambuf_iterator<char>(in), {}); }
    std::error_code ec;
    std::filesystem::remove(log, ec);
    if (!ok) return "cannot start " + std::string(tool);
    return code == 0 ? std::string() : (text.empty() ? std::string("glslang failed") : text);
#else
    (void)tool; (void)src; (void)defines; (void)out;
    return "hot reload compiles on Windows only";
#endif
}

// Compiles every variant of the group off the frame thread; on success queues one all-or-nothing module swap.
std::string compileGroup(const ShaderGroup& g, std::string_view srcDir) {
    const std::string tool = glslangPath();
    std::vector<std::pair<std::string, std::vector<uint32_t>>> modules;
    for (const auto& v : g.variants) {
        const auto src = std::filesystem::path(srcDir) / v.src;
        if (!std::filesystem::exists(src)) continue;
        const auto out = std::filesystem::path("shaders/vulkan") / (std::string(v.spv) + ".tune.spv");
        const std::string err = compile(tool, src, v.defines, out);
        auto code = readWords(out);
        std::error_code ec;
        std::filesystem::remove(out, ec);
        if (!err.empty()) return std::string(v.spv) + ": " + err;
        if (code.empty()) return std::string(v.spv) + ": no SPIR-V written";
        const auto live = readWords(std::filesystem::path("shaders/vulkan") / v.spv);
        if (!live.empty() && abiOf(live) != abiOf(code)) return std::string(v.spv) + ": descriptor/push-constant interface changed, kept old";
        modules.emplace_back(v.spv, std::move(code));
    }
    if (modules.empty()) return "no sources found in " + std::string(srcDir);
    mc2vk::infra::requestModuleReload(std::move(modules));
    return "compiled " + std::to_string(g.variants.size()) + " variants, swapping";
}

long long groupStamp(const ShaderGroup& g, std::string_view srcDir) {
    long long newest = 0;
    std::error_code ec;
    auto consider = [&](const std::filesystem::path& p) {
        const auto t = std::filesystem::last_write_time(p, ec);
        if (!ec) newest = std::max<long long>(newest, t.time_since_epoch().count());
    };
    for (const auto& v : g.variants) consider(std::filesystem::path(srcDir) / v.src);
    for (const auto& dir : {std::filesystem::path(srcDir) / "include", std::filesystem::path(srcDir) / ".." / "include"})
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) consider(it->path());
    return newest;
}

std::future<std::string> s_job;
int s_jobGroup = -1;

void startCompile(int gi) {
    if (s_job.valid()) return;
    auto& g = shaderGroups()[gi];
    g.status = "compiling...";
    s_jobGroup = gi;
    s_job = std::async(std::launch::async, [group = g, dir = std::string(s_srcDir)] { return compileGroup(group, dir); });
}

void pollShaders() {
    if (s_job.valid() && s_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        shaderGroups()[s_jobGroup].status = s_job.get();
        s_jobGroup = -1;
    }
    static auto last = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(1)) return;
    last = now;
    auto& groups = shaderGroups();
    for (int i = 0; i < static_cast<int>(groups.size()); ++i) {
        const long long stamp = groupStamp(groups[i], s_srcDir);
        if (groups[i].stamp == 0) { groups[i].stamp = stamp; continue; }   // first look: remember, do not rebuild
        if (stamp != groups[i].stamp && s_autoReload && !s_job.valid()) { groups[i].stamp = stamp; startCompile(i); }
    }
}

void drawShaders() {
    ImGui::InputText("Source dir", s_srcDir, sizeof(s_srcDir));
    ImGui::Checkbox("Recompile on file change", &s_autoReload);
    ImGui::TextDisabled("swap: %s", mc2vk::infra::moduleReloadStatus().c_str());
    auto& groups = shaderGroups();
    for (int i = 0; i < static_cast<int>(groups.size()); ++i) {
        ImGui::PushID(i);
        ImGui::SeparatorText(groups[i].name);
        ImGui::BeginDisabled(s_job.valid());
        if (ImGui::Button("Recompile + reload")) startCompile(i);
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", groups[i].status.c_str());
        for (const auto& v : groups[i].variants) ImGui::BulletText("%s <- %s", v.spv, v.src);
        ImGui::PopID();
    }
}

// ---- layout ----
constexpr ImGuiWindowFlags kDocked = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;

void drawStats(float w, float h) {
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    if (ImGui::Begin("##tune_stats", nullptr, kDocked | ImGuiWindowFlags_NoScrollbar)) {
        static float frameMs = 0.f;
        frameMs += (ImGui::GetIO().DeltaTime * 1000.f - frameMs) * 0.05f;
        mc2vk::gpuprof::PassStat rows[64];
        float span = 0.f;
        const uint32_t n = mc2vk::gpuprof::snapshot(rows, 64, &span);
        float calls = 0.f;
        for (uint32_t i = 0; i < n; ++i) calls += rows[i].calls;
        const auto& agg = gos_frame_pass_stats::GetFrameAggregates();
        const auto& pose = tune_mode::cameraPose();
        ImGui::Text("TUNE MODE [Ctrl+Shift+T]   mission %s   CPU frame %.2f ms   GPU %.2f ms   GPU scopes %.0f",
                    visualTuning_getActiveMission(), frameMs, span, calls);
        ImGui::Text("draws: terrain chunks %u  prop batches %u  mech instances %u  vfx %u",
                    agg.visibleTerrainChunks, agg.staticPropBatches, agg.mechBatchInstances, agg.vfxCount);
        ImGui::SameLine();
        if (pose.valid)
            ImGui::Text("   camera pos [%.1f, %.1f, %.1f] rot %.2f proj %.2f alt %.1f",
                        pose.pos[0], pose.pos[1], pose.pos[2], pose.rot, pose.proj, pose.alt);
        ImGui::TextDisabled("profile %s", visualTuning_getProfilePath());
    }
    ImGui::End();
}

void drawSide(std::string_view id, std::vector<Panel>& panels, bool withShaders, float x, float y, float w, float h) {
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    if (ImGui::Begin(id.data(), nullptr, kDocked)) {   // id: a string literal
        if (ImGui::BeginTabBar("##tabs")) {
            for (auto& p : panels)
                if (ImGui::BeginTabItem(p.name)) { drawPanel(p); ImGui::EndTabItem(); }
            if (withShaders && ImGui::BeginTabItem("Shaders")) { drawShaders(); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
}

}  // namespace

void draw() {
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_T)) tune_mode::setActive(!tune_mode::active());
    static bool s_wasActive = false;
    const bool on = tune_mode::active();
    if (on != s_wasActive) {   // draw counts are collected only while the strip shows them
        if (!on) liveBase().clear();
        gos_frame_pass_stats::SetCollect(on);
        s_wasActive = on;
    }
    if (!on) return;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;
    const float top = ImGui::GetTextLineHeightWithSpacing() * 3.f + ImGui::GetStyle().WindowPadding.y * 2.f;
    const float side = std::max(320.f, display.x * 0.22f);
    tune_mode::setViewFrac({side / display.x, top / display.y, 1.f - 2.f * side / display.x, 1.f - top / display.y});
    drawStats(display.x, top);
    drawSide("##tune_left", leftPanels(), true, 0, top, side, display.y - top);
    drawSide("##tune_right", rightPanels(), false, display.x - side, top, side, display.y - top);
    pollShaders();
}

}  // namespace TuneMode
