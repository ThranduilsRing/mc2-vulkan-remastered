// main: the start-up helpers -- DPI awareness, the player's saved content and relaunch start, the instrumentation banner,
// the pre-window resolution and the Vulkan backend bring-up. The orchestrator is in gameosmain.cpp.
#include "gameosmain_internal.h"
#include "../../code/net/user_paths.h"
#include "mc2fmt.h"
#include "../../GuiRuntime/PlayerFrontEnd.h"
#include "Gates/gate_cold.h"   // str<>()
#include "Gates/render_options_publish.h"
#include "RenderCore/DisplayFit.h"
#include "gos_render.h"
#include <SDL3/SDL.h>
#include <string>
#include <vector>
#include "gos_display_pick.h"
#include "early_cfg.h"
#include "vulkan_context.h"   // setPreferredDeviceUuid


// Set the DPI policy before SDL starts the video subsystem, which applies it to the process.
void initDpiAwareness() {
#ifdef PLATFORM_WINDOWS
    SDL_SetHintWithPriority("SDL_WINDOWS_DPI_AWARENESS",
        mc2::gate::get<"MC2_DPI_UNAWARE">() ? "unaware" : "permonitorv2", SDL_HINT_OVERRIDE);
#endif
}

// Load the player settings before any renderer or campaign data.
void initPlayerSettings() { PlayerFrontEnd::loadSettings(); }


// Read the instrumentation gates, initialise the object recon and emit the [INSTR v1] banner.
void initInstrBanner() {
    {
        const bool destr   = mc2::gate::get<"MC2_DESTROY_TRACE">();
        const bool smoke   = mc2::gate::get<"MC2_SMOKE_MODE">();
        const bool waterFp = mc2::gate::get<"MC2_GPU_DRIVEN_WATER">();
        const bool waterPc = false;
        const bool vpFast  = false;
        const bool vpPar   = false;
        // [OBJECT_RECON v1] read MC2_OBJECT_RECON_TRACY here so the gate is
        // live before any update kernel runs. drainPerFrame() lazy-inits
        // too, but eager init avoids missing the very-first-frame data.
        mc2_object_recon::initFromEnv();
        const bool objRecon = mc2_object_recon::g_enabled;
        const bool tInd    = gos_terrain_indirect::IsEnabled();
        const bool tIndP   = gos_terrain_indirect::IsParityCheckEnabled();
        const bool tIndM   = gos_terrain_indirect::IsMineEnabled();   // PR2c
        const bool tIndO   = gos_terrain_indirect::IsOverlayEnabled();  // PR2b
        const bool tIndOP  = gos_terrain_indirect::IsOverlayParityCheckEnabled();  // PR2b
        // Std rule ("0"/"false"/"off"/"no" are false, anything else true) is the ParseEnvBool the terrobj.cpp
        // reader uses, so the banner reflects the actual gate state.
        const bool suTrace = mc2::gate::get<"MC2_STATIC_UPDATE_TRACE">();
        // Default ON; MC2_GPU_CULL_SUBSTRATE=0 opts out.
        bool gpuCullSubstrate = mc2::gate::get<"MC2_GPU_CULL_SUBSTRATE">();
        bool gpuCullParity    = false;
        const bool shrHR      = mc2::gate::get<"MC2_SHADER_HOT_RELOAD">();
        const bool revZ       = false;
        // T3.1: (E) SpotLight_ -> real illumination. The
        // new TG_Light registration path is the unconditional production
        // behavior. MC2_SPOTLIGHT_REAL_TRACE counters remain (Debug
        // Instrumentation Rule: demote, don't delete) for future diagnostics.
        const char* build  = MC2_BUILD_GIT_SHA;
        // Grew 384 -> 512 -> 640 to absorb terrain_indirect{,_parity}
        // and gpu_objects fields without truncation.
        // Grew 640 -> 720 to absorb gpu_cull_substrate and gpu_cull_aabb_parity.
        // Grew 720 -> 768 to absorb terrain_indirect_mine (PR2c Stage 0c).
        // Grew 768 -> 832 to absorb terrain_indirect_overlay{,_parity} (PR2b).
        // Grew 832 -> 896 to absorb reverse_z_trace (reverse-Z float depth).
        // Grew 960 -> 1024 to absorb spotlight_real (T1.2, (E) SpotLight_ -> real).
        // Shrank back to 960 effective use post-T3.1 (spotlight_real field
        // removed); buffer kept at 1024 for future absorbers.
        // (water_skip_env field was tentatively added during the closed
        // water-projection-skip slice attempt; removed when the slice
        // closed — premise invalidated by Stage 0 M3 audit.)
        char _cbbuf[1024];
        mc2::fmt::to_buf(_cbbuf, "[INSTR v1] enabled: destroy={:d} smoke={:d} water_fp={:d} water_parity={:d} vp_fast={:d} vp_parity={:d} terrain_indirect={:d} terrain_indirect_parity={:d} terrain_indirect_mine={:d} terrain_indirect_overlay={:d} terrain_indirect_overlay_parity={:d} gpu_objects={:d} obj_recon_tracy={:d} static_update_trace={:d} static_prop_registry={:d} gpu_cull_substrate={:d} gpu_cull_aabb_parity={:d} shader_hot_reload={:d} reverse_z_trace={:d} camera_motion=1 build={}", mc2::fmt::as_i32(destr ? 1 : 0), mc2::fmt::as_i32(smoke ? 1 : 0), mc2::fmt::as_i32(waterFp ? 1 : 0), mc2::fmt::as_i32(waterPc ? 1 : 0), mc2::fmt::as_i32(vpFast ? 1 : 0), mc2::fmt::as_i32(vpPar ? 1 : 0), mc2::fmt::as_i32(tInd ? 1 : 0), mc2::fmt::as_i32(tIndP ? 1 : 0), mc2::fmt::as_i32(tIndM ? 1 : 0), mc2::fmt::as_i32(tIndO ? 1 : 0), mc2::fmt::as_i32(tIndOP ? 1 : 0), mc2::fmt::as_i32(1), mc2::fmt::as_i32(objRecon ? 1 : 0), mc2::fmt::as_i32(suTrace ? 1 : 0), mc2::fmt::as_i32(1), mc2::fmt::as_i32(gpuCullSubstrate ? 1 : 0), mc2::fmt::as_i32(gpuCullParity ? 1 : 0), mc2::fmt::as_i32(shrHR ? 1 : 0), mc2::fmt::as_i32(revZ ? 1 : 0), mc2::fmt::safe(build));
        puts(_cbbuf);
        crashbundle_append(_cbbuf);

        // [MATERIAL_GPU v4] startup banner — separate from [INSTR v1] to keep
        // that buffer size stable. Duplicates the getenv check because
        // s_materialGpuEnabled is a private file-scope static in the batcher
        // (not accessible cross-TU — Option A from MaterialGpu-2 spec §3).
        // v5: MC2_MATERIAL_GPU defaults ON; set to "0" to disable.
        {
            const bool matGpuOn = mc2::gate::get<"MC2_MATERIAL_GPU">();
            const bool matSampleOn = mc2::gate::get<"MC2_MATERIAL_GPU_SAMPLE">();
            char buf[96];
            mc2::fmt::to_buf(buf, "[MATERIAL_GPU v4] enabled={:d} sample={:d} binding=5 (default-ON; MC2_MATERIAL_GPU=0 disables)\n", mc2::fmt::as_i32(static_cast<int>(matGpuOn)), mc2::fmt::as_i32(static_cast<int>(matSampleOn)));
            MC2_DIAG_FPUTS(buf, stderr);
        }

        // GPU cull record schema selftest.
        {
            int gcFail = gpu_cull::gpu_cull_record_selftest();
            if (gcFail > 0) {
                MC2_DIAGFE(stderr, "[GPU_CULL v1] FATAL: selftest failed (%d); "
                                "GpuActorRecord layout corrupt, see log above.\n", gcFail);
                fflush(stderr);
                gosASSERT(false);
                abort();
            }
        }

        // C2: readback ring buffer three-tier selftest is called from within
        // readback_init() (at mission load) — not here. readback_init() requires GL
        // context + a valid maxActors count, so it cannot run at engine startup.
        // The selftest emits [GPU_CULL v1] event=readback_selftest pass=3 fail=0
        // to the mission log when MC2_GPU_CULL_READBACK=1 is set.
        // (No call needed here — readback_selftest() in readback.cpp is self-contained.)

        if (g_pzTrace) {
            char _pzbuf[256];
            mc2::fmt::to_buf(_pzbuf, "[PROJECTZ v1] enabled: trace={:d} heatmap={:d} summary={:d} guard_px={:d}", mc2::fmt::as_i32(g_pzDoTrace ? 1 : 0), mc2::fmt::as_i32(g_pzDoHeatmap ? 1 : 0), mc2::fmt::as_i32(g_pzDoSummary ? 1 : 0), mc2::fmt::as_i32(g_pzGuardPx));
            puts(_pzbuf);
        }
    }
}

// Publish the render options (options.cfg, then the MC2_OPTIONS_OVERRIDE test channel) before the window and the renderer exist: the
// shader-define and pipeline readers run during renderer start-up, long before CPrefs loads the file. CPrefs::load() reports the file's rejected
// entries and CPrefs::applyPrefs() publishes the validated values again and reports the override's, so this early pass logs nothing.
void initRenderOptionsFromConfig() {
    (void)mc2::options::publishFromInstall(mc2::net::userFile("options.cfg").c_str());   // the player's file: the user directory on Linux and macOS
}

// Pick the pre-window resolution and fullscreen state from the environment or options.cfg.
void initResolutionFromConfig() {
    // Pre-window resolution bootstrap (ui-phase1: supersedes [HUD-RES-CLAMP v1]).
    //
    // GetGameOSEnvironment (mechcmd2.cpp) hardcodes 800x600.  prefs.load()
    // + gos_SetScreenMode run inside InitializeGameEngine — after the window
    // is already created — so the window and all UI coordinate math start
    // with the wrong dimensions.
    //
    // Fix: read ResolutionX/Y (and FullScreen) from options.cfg here, before
    // create_window, so the window is sized correctly from the first frame.
    // Uses a simple line scanner to avoid pulling in the full FitIniFile stack
    // before the GL context exists.  Falls back to 800x600 if the file is
    // absent or the keys are missing.
    //
    // Env var overrides (highest priority, useful for CI/smoke/debugging):
    //   MC2_WIDTH=<px>   MC2_HEIGHT=<px>
    //
    // The old [HUD-RES-CLAMP v1] hardcoded 800x600 unconditionally to keep the
    // legacy 2D HUD's layout correct; that was a stopgap for the pre-ImGui HUD
    // and is retired now that the defs/ImGui UI drives real-resolution layout.
    {
        const int envW = mc2::gate::isSet<"MC2_WIDTH">() ? mc2::gate::get<"MC2_WIDTH">() : 0;
        const int envH = mc2::gate::isSet<"MC2_HEIGHT">() ? mc2::gate::get<"MC2_HEIGHT">() : 0;
        const bool envSize = mc2::gate::isSet<"MC2_WIDTH">() || mc2::gate::isSet<"MC2_HEIGHT">();

        // options.cfg is always read: the size override only replaces the size, never the saved devices, monitor or fullscreen.
        mc2::earlycfg::StartupCfg cfg;
        bool haveCfg = false;
        if (FILE* f = std::fopen(mc2::net::userFile("options.cfg").c_str(), "r"))
        {
            std::string text;
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
            std::fclose(f);
            cfg = mc2::earlycfg::parseStartup(text);
            haveCfg = true;
            if (!cfg.gpuUuid.empty()) mc2vk::setPreferredDeviceUuid(cfg.gpuUuid);   // the Video card the player picked, read when the device is chosen
            mc2::earlycfg::g_audioDevice = cfg.audioDevice;
        }
        mc2::earlycfg::applySizeOverride(Environment.screenWidth, Environment.screenHeight, cfg, envW, envH);
        if (cfg.fullscreenSet) Environment.fullScreen = cfg.fullscreen ? 1 : 0;

        // The displays are listed on every interactive start, with or without an options.cfg, so the Monitor selector always has them.
        // A saved size the display cannot show (4096x2160 on a 3840x2160 desktop) runs at the largest size that fits (unless MC2_WIDTH/HEIGHT
        // chose the size). options.cfg is left alone; only the options screen's Save writes it.
        if (!gos_UnattendedRunRequested() && !SmokeMode::state().enabled && !SmokeMode::state().headless &&
            SDL_InitSubSystem(SDL_INIT_VIDEO))
        {
            {
                {
                    const std::string& monitorWanted = cfg.monitor;   // a display label, empty = primary
                    // The display the window opens on: the saved Monitor label, else the primary display.
                    SDL_DisplayID chosenDisplay = SDL_GetPrimaryDisplay();
                    {
                        int nDisp = 0;
                        SDL_DisplayID* ids = SDL_GetDisplays(&nDisp);
                        std::vector<std::string> names;
                        for (int i = 0; ids && i < nDisp; ++i)
                        {
                            const char* n = SDL_GetDisplayName(ids[i]);
                            names.emplace_back(n ? n : "");
                        }
                        names = mc2::displaypick::labels(names);   // identical monitors get "#2", "#3" so a saved choice names one display
                        const auto mp = mc2::displaypick::pick(names, monitorWanted);
                        if (mp.index >= 0) chosenDisplay = ids[mp.index];
                        else if (mp.fellBack)
                            mc2::fmt::print_out("[MONITOR] saved display \"{}\" is not attached; using the primary display (options.cfg unchanged)\n", monitorWanted);
                        mc2::displaypick::g_displayNames = names;
                        mc2::displaypick::g_chosenDisplayId = static_cast<unsigned>(chosenDisplay);
                        SDL_free(ids);
                    }
                    const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(chosenDisplay);
                    if (!envSize && dm && dm->w > 0 && dm->h > 0)
                    {
                        // The saved size, read once: the fit test, the mode choice and the log line all use it.
                        const int savedW = Environment.screenWidth;
                        const int savedH = Environment.screenHeight;
                        std::vector<mc2::displayfit::Mode> offered;
                        // The mode list is only read when the saved size does not fit: listing every mode of a 4K display costs about two
                        // seconds, all of it before the window exists.
                        if (!mc2::displayfit::fits(savedW, savedH, dm->w, dm->h))
                        {
                            int nModes = 0;
                            SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(chosenDisplay, &nModes);
                            for (int i = 0; modes && i < nModes; ++i) offered.push_back({ modes[i]->w, modes[i]->h, 0 });
                            SDL_free(modes);
                        }
                        const auto pick = mc2::displayfit::chooseStartup(savedW, savedH, offered, dm->w, dm->h);
                        if (pick.fellBack)
                        {
                            mc2::fmt::print_out("[RESOLUTION] saved {:d}x{:d} is not available on this display ({:d}x{:d}); running {:d}x{:d} (options.cfg unchanged)\n",
                                mc2::fmt::as_i32(savedW), mc2::fmt::as_i32(savedH),
                                mc2::fmt::as_i32(dm->w), mc2::fmt::as_i32(dm->h), mc2::fmt::as_i32(pick.w), mc2::fmt::as_i32(pick.h));
                            Environment.screenWidth = pick.w;
                            Environment.screenHeight = pick.h;
                        }
                        // A fullscreen start without a picked size runs at desktop size once shown: create the window at that size, so the
                        // swapchain and scene images are made once and not again after the show.
                        if (Environment.fullScreen && mc2::earlycfg::savedPick(cfg.width, cfg.height, cfg.picked).w == 0)
                        {
                            Environment.screenWidth = dm->w;
                            Environment.screenHeight = dm->h;
                        }
                    }
                }
            }
        }
        // The size a fullscreen entry applies as the exclusive mode: the player's pick (fitted to the display like the window size), else 0,0 = the
        // desktop size. A stored 800x600 without the pick mark is the v0.4-beta default and a fresh install has no size: both start at desktop size.
        mc2::earlycfg::setStartupPick(cfg, envSize, Environment.screenWidth, Environment.screenHeight);
        if (envSize)
            mc2::fmt::print_out("[RESOLUTION] Pre-window: {:d}x{:d} (from MC2_WIDTH/MC2_HEIGHT env)\n",mc2::fmt::as_i32(Environment.screenWidth), mc2::fmt::as_i32(Environment.screenHeight));
        else if (haveCfg)
            mc2::fmt::print_out("[RESOLUTION] Pre-window: {:d}x{:d} fullscreen={:d} (from options.cfg)\n",mc2::fmt::as_i32(Environment.screenWidth), mc2::fmt::as_i32(Environment.screenHeight), mc2::fmt::as_i32(Environment.fullScreen));
        else
            mc2::fmt::print_out("[RESOLUTION] Pre-window: {:d}x{:d} (options.cfg not found, using defaults)\n",mc2::fmt::as_i32(Environment.screenWidth), mc2::fmt::as_i32(Environment.screenHeight));
    }
}
