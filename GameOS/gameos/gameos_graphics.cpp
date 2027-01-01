// Renderer lifecycle and glue: the shader-flag gate readers, gosRenderer init/destroy/frame hooks, the renderer C-API entry points and the
// texture-id accessors. Mesh draws, water, terrain bridges, shadows, terrain parameters, HUD text, the gos_* C API and overlays are in
// gameos_graphics_{draw,water,bridge,shadow,tparams,hud,capi,overlay}.cpp; the classes they share are in
// gameos_graphics_material_internal.h and gameos_graphics_renderer_internal.h.
#include "gameos_graphics_material_internal.h"
#include "mc2fmt.h"
#include "vk_scene_readback.h"
#include "texture_decode.h"
#include "ui_texture.h"
#include "vulkan_context.h"
#include "vk_texture_residency.h"
#include "engine_present_vk.h"
#include "present_thread.h"
#include "load_status.h"
#include "Gates/gate.h"
#include <cstdio>
#include "utils/mc2log.h"
#include <algorithm>
gosRenderer* g_gos_renderer = nullptr;
// The mission finalizer holds the renderer together with the frozen source snapshots.
void gosRendererPrepareHudTextures() {
    if (!g_gos_renderer) return;
    mc2vk::present_thread::waitIdle(); // Sealing alone still permits the worker's present tail.
    auto& present = mc2vk::getOrCreateEnginePresentVk();
    for (size_t handle = 1; handle < g_gos_renderer->getTextureListSize(); ++handle) {
        auto* texture = g_gos_renderer->getTextureIfPresent(handle);
        if (!texture) continue;
        gosTextureInfo info;
        texture->getTextureInfo(&info);
        // Mission-admitted alpha sprites also use the HUD/VFX tail's RGBA mirror.
        if ((info.format_ == gos_Texture_Alpha || info.format_ == gos_Texture_Detect) && texture->getBlocks()) texture->ensureRgbaMirror();
        const std::string_view asset(texture->sourceName());
        if (asset != "generated/hud/icon-registry" && asset != "generated/hud/frame-atlas" &&
            asset.find("a_compass.tga") == std::string_view::npos) continue;
        if (!texture->ensureRgbaMirror()) continue;
        mc2vk::VkHudDraw draw;
        draw.kind = static_cast<uint32_t>(asset == "generated/hud/frame-atlas" ? kHudQuadBatch : kHudTriBatch);
        draw.textureHandle = static_cast<uint32_t>(handle);
        draw.textureSerial = texture->getContentSerial();
        draw.textureWidth = info.width_;
        draw.textureHeight = info.height_;
        draw.textureRgba = texture->getRgbaMirror();
        const bool ready = present.prepareHudTexture(draw);
        if (mc2_diag::tagRequested("HUD_LOAD_PREPARE")) {
            const unsigned size[2] = {draw.textureWidth, draw.textureHeight};
            std::fprintf(stderr, "[HUD_LOAD_PREPARE] handle=%u serial=%u kind=%u wh=%ux%u asset=%s ready=%d\n",
                draw.textureHandle, draw.textureSerial, draw.kind, size[0], size[1],
                texture->sourceName(), ready ? 1 : 0);
        }
    }
}

void gosRendererReleaseHudTextures(uint32_t handle) {
    mc2vk::getOrCreateEnginePresentVk().releaseHudTextures(handle);
}

static bool isAllConcreteTerrainBatch(const gos_VERTEX* vertices, int count) {
    constexpr unsigned kConcreteTag = 3u;
    if (!vertices || count <= 0) return false;
    return std::all_of(vertices, vertices + count,
                       [](const gos_VERTEX& v) { return (v.frgb & 0xffu) == kConcreteTag; });
}
// TERRAIN-NORMAL-ARRAY: save/restore all GL pixel transfer, PBO, and texture
// binding state that glGetTexImage / glTexSubImage3D are sensitive to.
// Construct once, destructor restores. Use in any function that calls
// glGetTexImage or bulk texture upload to avoid clobbering surrounding state.
// GAMEOS-GRAPHICS-SPLIT-1 slice 2: GlPixelStoreGuard moved to
// gameos_graphics_internal.h (used by gosTexture Lock/Unlock inline methods).
// Single-source gate for the sampler2DArray terrain normal path.
// Used by shader prefix injection AND all bind paths — must agree for the
// lifetime of compiled programs. Evaluated once at startup via static.
bool terrainNormalArrayEnabled() {
    // DEFAULT ON (was opt-in). The sampler2DArray path is the only one whose
    // build runs at the clean terrain/shadow bind sites; the terrain LOD chunk
    // renderer needs the array populated to apply material detail normals.
    // Visual is identical to the legacy individual-sampler path by design
    // (validated 5/5 ON). Explicit MC2_TERRAIN_NORMAL_ARRAY=0 forces the old
    // individual-sampler path.
    static const bool enabled = true;
    return enabled;
}

// STATIC-SHADOW-BANDING-1: default ON (2026-07-18, was OFF). Raises the LOD-based static-shadow PCF
// tap floor (gos_terrain.frag's `shadowTaps` ladder 16/8/4) to 16/12/8 so the
// wide adaptive-radius PCF used on flat terrain (see shadow.hglsl's
// gradient-adaptive `adaptiveScale`) doesn't undersample the Poisson disk at
// mid/far LOD. Root cause: on FLAT terrain the radius widens toward 3.2x while
// tap count drops to 8 (mid) or 4 (far) for perf — wide-radius + few-taps is
// the textbook Poisson-disk banding/ring artifact, most visible on smoothly
// varying receivers (rolling grass), NOT a shadow-map resolution or depth
// issue. Killswitch "=0" => byte-identical legacy (shadowTaps stays 16/8/4).

// STATIC-SHADOW-BANDING-2 (on by default since 2026-07-18). The first fix only raised the tap
// count, which did not cure banding on terrain. Cause: the shadow bias was evaluated against a
// constant up-facing normal in the terrain fragment shader, so it never followed real slope.
// This second gate feeds the height-derived slope normal to the shadow bias alone (lighting
// keeps its own normal). Independent of the tap-count gate. Setting "=0" restores the flat
// normal, identical to the old output.

// TERRAIN-SHADOW-GUARD-1 (MC2_TERRAIN_SHADOW_GUARD_CLAMPED_SUN, DEFAULT ON,
// "=0" kills). The shadow MATRICES are built from an altitude-clamped sun
// (mc2ClampShadowSunAltitude, gos_postprocess.cpp, 15deg min) but shadow.hglsl's
// back-face guard `if (NdotL < 0.05) return 1.0;` dotted the RAW authored sun.
// Under MC2_SHADOW_STATIC_BANDFIX_V2 (default ON) `normal` is reset to flat-up
// immediately before that guard, so on terrain it reduces to
// `terrainLightDir.z < 0.05`. mc2_10 authors LightDirPitch=180 -> z = 0 ->
// EVERY terrain pixel early-outs fully lit while props/mechs keep their shadows
// via the unguarded path. Feeding the guard the same clamped sun the matrices
// used restores them. No-op wherever sin(authored altitude) >= sin(15deg)
// (mc2_01=50deg, mc2_03=46deg, mc2_24=75deg -> byte-identical).

// mc2ShadowMinSunAltDeg() is defined in gos_postprocess.cpp (declared in
// gameos.hpp) so the GLSL clamp and the C++ matrix clamp can never drift apart.
//
// Emits "#define MC2_SHADOW_MIN_SUN_SIN <sin(minAlt)>" for shader prefixes whose
// program consumes shadow.hglsl with the terrain sun. Returns "" when the gate is
// off or the clamp is disabled -> shadow.hglsl's 0.0 default -> identity -> the
// compiled shader is byte-identical to legacy.

// VK-PARITY-SHADOW-1: single producer of the terrain shadow knob set (see gameos.hpp).
// Values are round-tripped through the SAME printf formats the #define injection uses
// (%.1f wu, %.2f max, %.8f sin) so GL (compile-time literal) and VK (UBO float) agree.

// WATER-BIAS-LINEARIZE-1: bias-mode selector for the FAST water regime.
// Default 0 = distance-proportional bias (clip.z += F_REL*clip.z; world error
// ~ linear in distance, kills the far-field water-over-ridge z-fight).
// MC2_WATER_BIAS_LEGACY=1 -> 1 = legacy constant NDC offset
// (clip.z += FUDGE*clip.w). Consumed by both fast water VS variants and the
// gpu_driven_water.comp pzOk admission gate (all three MUST agree; see
// mclib/terrain_depth_bias.h). Exported via gameos.hpp for the water-stream TU.
int mc2WaterBiasLegacy() {
    return 0;
}

gosRenderer* getGosRenderer() { return g_gos_renderer; }

// For the per-frame entry points below: the hosts call them only between gos_CreateRenderer and gos_DestroyRenderer.
static gosRenderer& liveRenderer() {
    gosASSERT(g_gos_renderer != nullptr);
    return *g_gos_renderer;
}

const std::string gosRenderer::s_Foreground("Foreground");

// The HUD-scale and UI-canvas state globals live in gameos_graphics_params.cpp and are
// declared extern in gameos_graphics_internal.h.

static void reservePlaceholderTexture() {
    // Handle 0 means "no texture" throughout the game, so slot 0 is taken by a 1x1 stand-in.
    ZoneScopedN("gosRenderer::init dummyTexture");
    const DWORD handle = gos_NewEmptyTexture(gos_Texture_Solid, "DEBUG_this_is_not_a_real_texture_debug_it!", 1);
    (void)handle;
    gosASSERT(handle == INVALID_TEXTURE_ID);
}

void gosRenderer::init()
{
    ZoneScopedN("gosRenderer::init");
    this->initRenderStates();
    // Pixel space to clip space: x' = 2x/w - 1, y' = 1 - 2y/h, z unchanged.
    const float invHalfW = 2.0f / static_cast<float>(width_);
    const float invHalfH = -2.0f / static_cast<float>(height_);
    projection_ = mat4(vec4(invHalfW, 0.0f, 0.0f, -1.0f),
                       vec4(0.0f, invHalfH, 0.0f, 1.0f),
                       vec4(0.0f, 0.0f, 1.0f, 0.0f),
                       vec4(0.0f, 0.0f, 0.0f, 1.0f));

    const graphics::PixelExtent area = graphics::drawable_extent(win_h_);
    Environment.drawableWidth = area.width;
    Environment.drawableHeight = area.height;
    setupViewport(true, 1.0f, true, DWORD{0},
                  0.0f, 0.0f, 1.0f, 1.0f);
    {
        ZoneScopedN("gosRenderer::init meshes");
        text_ = gosMesh::makeMesh(4024 * 6);
        gosASSERT(text_);
    }
    break_on_draw_call_ = pendingRequest = false;
    num_draw_calls_ = num_draw_calls_to_draw_ = break_draw_call_num_ = 0;
    reservePlaceholderTexture();
    fog_color_ = vec4(1.0f);
    gos_TerrainLodChunk_Init();
}

void gosRenderer::initHeadless() {
    break_on_draw_call_ = pendingRequest = false;
    num_draw_calls_ = num_draw_calls_to_draw_ = break_draw_call_num_ = 0;
    reservePlaceholderTexture();
    fog_color_ = vec4(1.0f);
}

void gosRenderer::destroy()
{
    gos_TerrainLodChunk_Destroy();

    gosMesh::destroy(text_);

    // Before the texture table: ~gosFont gives its atlas back through gosRendererDeleteTexture.
    for(auto & fontElem : fontList_) {
        while(gosFont::destroy(fontElem)) {};
    }
    fontList_.clear();

    for(auto & textureElem : textureList_) {
        delete textureElem;
    }
    textureList_.clear();

}

// META-FIX INFRA-1: diagnostic mirror sink for mc2AuditLine. mclib's audit
// emitter must not link mc2_diag directly (tools that skip
// diagnostic_trace.cpp still link mclib), so GameOS registers this sink once
// the JSONL trace is up. Mirrored events land under tag "AUDIT" (add AUDIT to
// MC2_DIAG_TAGS to capture them).
static void mc2AuditDiagSink(const char* line) {
    if (!mc2_diag::enabled()) return;
    char esc[1024];
    size_t o = 0;
    for (const char* p = line; *p && o + 8 < sizeof(esc); ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c == '"' || c == '\\') { esc[o++] = '\\'; esc[o++] = static_cast<char>(c); }
        else if (c < 0x20) {
            o += static_cast<size_t>(mc2::fmt::to_buf_n(esc + o, sizeof(esc) - o, "\\u{:04x}", mc2::fmt::as_u32(static_cast<unsigned>(c))));
        } else {
            esc[o++] = static_cast<char>(c);
        }
    }
    esc[o] = '\0';
    char buf[1200];
    mc2::fmt::to_buf(buf, "{{\"line\":\"{}\"}}", mc2::fmt::safe(esc));
    mc2_diag::writeEvent("AUDIT", 1, 0, buf);
}

void gos_CreateRenderer(graphics::RenderWindowHandle win_h, int w, int h) {
    ZoneScopedN("gos_CreateRenderer");

    g_gos_renderer = new gosRenderer(win_h, w, h);
    g_gos_renderer->init();

    gosPostProcess* pp = new gosPostProcess();
    pp->init(w, h);
    if (mc2::gate::get<"MC2_DEV">() && !mc2vk::sceneReadbackSelfTest()) {   // a player start does not run the self-test
        mc2::fmt::print_err("[VK_SCENE_READBACK] selftest result=FAIL\n");
        std::abort();
    }

    // Initialize diagnostic JSONL trace. Session id shared with debug_state_dump
    // so MCP can correlate JSONL events with render-state snapshots by session_id.
    mc2_diag::init(mc2_debug_state::getSessionId(), _getpid());

    // META-FIX INFRA-1: route gated audit marker lines into the JSONL trace.
    mc2AuditSetSink(&mc2AuditDiagSink);

    // BUILD — one-shot build metadata; fires immediately after init().
    {
        char buf[512];
        mc2::fmt::to_buf(buf,
            "{{\"commit\":\"{}\","
            "\"dirty\":{},"
            "\"branch\":\"{}\","
            "\"build_time\":\"{}\","
            "\"config\":\"{}\","
            "\"platform\":\"windows\"}}",
            mc2::fmt::safe(MC2_BUILD_GIT_SHA), MC2_BUILD_GIT_DIRTY ? "true" : "false",
            mc2::fmt::safe(MC2_BUILD_GIT_BRANCH), mc2::fmt::safe(MC2_BUILD_TIME_ISO), mc2::fmt::safe(kDiagBuildConfig));
        mc2_diag::writeEvent("BUILD", 1, 0, buf);
    }

    // Report the actual native device selected by the shared owner.
    {
        const char* name = "unavailable";
        if (mc2vk::engineVulkanContextValid())
            name = mc2vk::getOrCreateEngineVulkanContext().health().deviceName;
        char buf[512];
        mc2::fmt::to_buf(buf, "{{\"backend\":\"vulkan\",\"device\":\"{}\"}}", mc2::fmt::safe(name));
        mc2_diag::writeEvent("DEVICE", 2, 0, buf);
    }

}

// --headless (docs/sim/headless-load.md): a renderer object with no window, no meshes and no device, so the texture list, font list and
// screen-mode state that mission load fills exist. Mirrors gosRenderer::init minus every device call.
void gos_CreateRendererHeadless(int w, int h) {
    g_gos_renderer = std::make_unique<gosRenderer>(nullptr, w, h).release();
    Environment.drawableWidth = w;
    Environment.drawableHeight = h;
    g_gos_renderer->initHeadless();
}

void gos_DestroyRenderer()
{
    // Flush diagnostics first: both calls read render and postprocess state that the
    // teardown below invalidates.
    mc2_debug_state::writeShutdownState();
    mc2_diag::shutdown();

    if (gosPostProcess* post = getGosPostProcess()) {
        post->destroy();
        delete post;
    }
    gosRenderer* const renderer = g_gos_renderer;
    renderer->destroy();
    delete renderer;
    g_gos_renderer = nullptr;
}

void gos_RendererBeginFrame()
{
    gosRenderer& renderer = liveRenderer();
    // Both hosts must let legacy quads through ahead of world and selection overlays.
    g_disable_quads = false;
    mc2::load::g_rendererFrameDepth.fetch_add(1, std::memory_order_relaxed);
    renderer.beginFrame();
}

void gos_RendererEndFrame()
{
    liveRenderer().endFrame();
    if (mc2::load::g_rendererFrameDepth.load(std::memory_order_relaxed) > 0) mc2::load::g_rendererFrameDepth.fetch_sub(1, std::memory_order_relaxed);
    // [B1 C16] gosFX heap + child counter tick; env-gated; no-op when OFF.
    ::gosFX::DiagFrameTick();
}

void gos_RendererFlushHUDBatch() {
    liveRenderer().flushHUDBatch();
}

// Note: endScene() on the postprocess chain leaves no vertex array bound, so draw
// callers running after it (the projectz overlay, for one) have to rebind first.

// GAMEOS-GRAPHICS-SPLIT-1 slice 5: logical-canvas size shims for extraction
// TUs (gameos_graphics_params.cpp) that must not see the gosRenderer class.
// Return 0 when the renderer does not exist yet (callers treat 0 as "no-op").
int gosRendererLogicalWidth()  { return g_gos_renderer ? g_gos_renderer->getWidth()  : 0; }
int gosRendererLogicalHeight() { return g_gos_renderer ? g_gos_renderer->getHeight() : 0; }

bool gos_RendererResizePending() { return liveRenderer().resizePending(); }   // a mode change the frame applies after process_events

void gos_RendererHandleEvents() {
    liveRenderer().handleEvents();
}

// ── End world-space overlay batch API ─────────────────────────────────────────

// Resolve a gosTextureHandle to the underlying raw GL texture name for
// consumers outside this TU (gos_static_prop_batcher). Returns 0 on
// invalid handle — caller should treat 0 as "unbind / default white".
uint64_t gos_GetTextureGeneration() { return gosTexture::texelGeneration; }

GosTexels gos_GetTextureTexels(uint32_t gosHandle) {
    GosTexels out;
    if (gosHandle == INVALID_TEXTURE_ID || !g_gos_renderer) return out;
    if (gosHandle >= g_gos_renderer->getTextureListSize()) return out;
    gosTexture* tex = g_gos_renderer->getTexture(gosHandle);
    if (!tex) return out;
    gosTextureInfo info;
    tex->getTextureInfo(&info);
    out.width = static_cast<uint32_t>(info.width_);
    out.height = static_cast<uint32_t>(info.height_);
    if (auto blocks = tex->getBlocks()) {
        out.vkFormat = tex->getBlockVkFormat();
        out.mipCount = tex->getMipCount();
        out.bytes = std::move(blocks);
    } else if (tex->hasRgbaMirror()) {
        out.vkFormat = mc2tex::kVkFormatRgba8Unorm;
        out.bytes = tex->getRgbaMirror();
    } else {
        static int s_noTexelLogs = 0;
        if (++s_noTexelLogs <= 8)
            MC2_LOG(Core, Warn, "[TEXTURE_RGBA v1] handle {:d} has no CPU texels; the importers draw it untextured",
                    mc2::fmt::as_u32(gosHandle));
        out.status = GosTexels::Status::Unavailable;
        return out;
    }
    out.status = GosTexels::Status::Ready;
    return out;
}

// P1-1: FX-GPU-1 Phase 1 — narrow GL-name resolver for the GPU particle
// bridge. Declared in GameOS/include/gameos.hpp and called at flush time.
// Delegates to gos_GetGLTextureId; the DWORD parameter matches the GOS
// texture handle convention used by gosFX/MLR.
uint64_t gos_GetUiTextureId(DWORD handle) {
    if (!mc2vk::uiTextureServiceReady()) return 0;
    const auto source=gos_GetTextureTexels(handle);
    if (source.status!=GosTexels::Status::Ready) return 0;
    return mc2vk::getOrCreateEngineVulkanContext().textures().legacyUiId(handle,source.width,source.height,
        mc2vk::texelFormat(source.vkFormat),source.bytes);
}
uint64_t gos_GetMaterialTextureId(DWORD handle) {
    if (!mc2vk::uiTextureServiceReady()) return 0;
    const auto texels=gos_GetTextureTexels(handle);
    if (texels.status!=GosTexels::Status::Ready || !texels.bytes) return 0;
    return mc2vk::getOrCreateEngineVulkanContext().textures().legacyUiId(handle,texels.width,texels.height,
        mc2vk::texelFormat(texels.vkFormat),texels.bytes,false,g_gos_renderer->getTexture(handle)->wantsMipmaps(),texels.mipCount);
}

const float* gos_GetProj2ScreenMat4() {
    if (!g_gos_renderer) return nullptr;
    return reinterpret_cast<const float*>(&g_gos_renderer->getProj2Screen());
}

const float* gos_GetTerrainMVPMat4() {
    const bool rendererOk = (g_gos_renderer != nullptr);
    const bool valid      = rendererOk && g_gos_renderer->isTerrainMVPValid();
    const float* p        = valid ? reinterpret_cast<const float*>(&g_gos_renderer->getTerrainMVP()) : nullptr;

    // [MVP_DIAG v1] S2.7 — log get_mvp entry, throttled. If valid,
    // also dump row0 from the cache to compare against set_mvp row0.
    if (g_mvpDiagFrame == 1 || g_mvpDiagFrame == 5 ||
        g_mvpDiagFrame == 30 || g_mvpDiagFrame == 120) {
        static long s_lastLogged = -1;
        if (s_lastLogged != g_mvpDiagFrame) {
            s_lastLogged = g_mvpDiagFrame;
            MC2_DIAGFE(stderr,
                    "[MVP_DIAG v1] event=get_mvp frame=%ld renderer=%p valid=%d ptr=%p\n",
                    g_mvpDiagFrame, static_cast<void*>(g_gos_renderer), valid ? 1 : 0, static_cast<void*>(const_cast<float*>(p)));
            if (p) {
                MC2_DIAGFE(stderr,
                        "[MVP_DIAG v1] event=get_mvp_row0 frame=%ld row0=[%g %g %g %g]\n",
                        g_mvpDiagFrame, p[0], p[1], p[2], p[3]);
            }
            fflush(stderr);
        }
    }
    return p;
}

// TERRAIN-SHORELINE-MASK-1: shared render-shader clock, same computation as
// the water fast-path's "time" uniform (SmokeMode fixed-timestep override for
// deterministic capture, else wall-time since renderer init). Consumed by the
// chunk terrain frag's shoreline wet/foam band (f(worldPos,time) ONLY — no
// camera dependence, matching the water FS's camera-independence ruling).
float gos_GetShaderClockSeconds() {
    return g_gos_renderer ? g_gos_renderer->getShaderClockSeconds() : 0.0f;
}

// gos_GetTerrainTeseProgram removed in Task 7b (UBO pivot).
// Per-program upload approach retired; UnifiedProjectionUBO at binding=0
// reaches all material-variant programs by binding point.

#include "gameos_graphics_debug.cpp"
