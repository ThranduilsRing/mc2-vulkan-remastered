#include "Platform/Process.hpp"
// gos_visual_capture.cpp - Slice S9 v1 implementation. See header for scope.
//
// Determinism notes (the S9 gate):
//   * PNG bytes are produced by our own writer (Sub/Up row filter, zlib level 1
//     in 4 fixed row bands joined in row order, our own CRC32) so the same
//     pixels always yield the same file bytes: zlib is the pinned 1.3.1 source,
//     the bands do not depend on thread timing, no timestamp chunk.
//   * The pixel source is the offscreen scene FBO (RGBA16F clamped to 8-bit by
//     the driver on readback), the same target the legacy [SCREENSHOT v1] path
//     reads -- robust to a minimized/occluded window (FBO 0 reads black).
//   * Bookmark replay hard-sets the camera via setPosition(pos,false) /
//     setRotation(...) -- bypassing swoop/goal interpolation -- and settles N
//     frames before reading, flushing chunk-LOD (frame N-1 MVP latency),
//     shadow warmup, and bloom history.
//
// v1.5 DETERMINISM (the sim-freeze fix):
//   * The v1 capture was nondeterministic: scenarioTime kept advancing across
//     the settle window, so water UV scroll, gosFX phase, light flicker, and
//     unit motion differed run-to-run (47-58% of pixels with small deltas).
//   * v1.5 fix: the bookmark sweep now PAUSES the mission (menu-less, no sound,
//     no HUD overlay) BEFORE the first settle frame. mission.cpp:531 gates
//     `scenarioTime += ...` AND all unit/sensor/collision updates behind
//     isPaused(), so a paused mission freezes the exact clock that drives every
//     animated source. Because the freeze is held for the WHOLE sweep,
//     scenarioTime is constant across bookmarks AND identical between two runs
//     that reach the trigger frame with the same frozen state -> water/FX/light
//     phase and unit positions are byte-identical -> captures are byte-stable.
//   * The sweep fires at a fixed trigger frame (MC2_VISUAL_CAPTURE_FRAME,
//     default 120) so both runs trigger with the same frozen sim state. We
//     pause, hold-camera + settle (render-only; sim frozen so settle just
//     flushes texture streaming / chunk-LOD admission / shadow warmup / bloom
//     history), capture, advance. After the sweep we restore the camera pose
//     (position + rotation + ALTITUDE) and the pre-sweep pause flags verbatim,
//     so a continuing sim resumes exactly as before.
//   * Chunk-MVP latency: chunk dispatch uses the frame N-1 MVP. With a frozen
//     camera held for settleFrames >= 2 the N-1 MVP equals the current MVP, so
//     it converges. Default settle 30 is comfortably >= 2.
//
// Single-frame free-capture mode (MC2_VISUAL_CAPTURE_FRAME WITHOUT a bookmark
// file) is EYEBALL MODE: in a panning/animated mission it is inherently
// nondeterministic (the sim is live at that frame). We KEEP it for quick visual
// spot-checks but it is NOT byte-stable. Only the bookmark sweep is the
// deterministic gate path. (We deliberately do not pause-freeze free mode: it
// has no fixed camera pose to hold, so freezing would not make it stable.)
// When a bookmark file IS configured the free-capture path is fully suppressed
// (before/during/after the sweep) so a bookmark run emits ONLY deterministic
// bookmark PNGs and zero frame*.png -- see active() / onPostRenderFrame().
#include "mc2_czstring.h"
#include "gos_visual_capture.h"
#include "visual_capture_live_settle.h"
#include <string_view>
namespace mc2vk::gpuprof { void poseBegin(); void poseEnd(std::string_view name); }   // vk_gpu_profile.cpp
extern float scenarioTime;   // mclib/timing.h; CAPTURE-LIVE-CLOCK reads it to time the live settle

#include "gos_smoke.h"


#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <algorithm>
#include <array>
#include <cerrno>
#include "player_screenshot.h"   // pathFromUtf8
#include <zlib.h>
#include <system_error>
#include <thread>
#ifdef __APPLE__
#include <crt_externs.h>
#endif

#include "render_backend_select.h"
#include "build_identity.h"  // Stable build identity declarations
#include "diagnostic_trace.h"

// Game Camera global `eye` + hard-set API (setPosition/setRotation). Use the
// explicit mclib path: the GameOS-local "utils/camera.h" is a different GL
// helper struct, and a bare "camera.h" would be ambiguous on the include path.
#include "../../mclib/camera.h"

// VK-FIELD-VFX-8: fixture-armed fire-event capture frame (defined mclib/tgl.cpp;
// armed by the MC2_FX_FORCE_SPAWN fixture in code/warrior.cpp).
extern uint32_t g_mc2FxFireCaptureFrame;

// Mission sim-freeze hooks for deterministic capture. We do NOT include the
// game's missiongui.h here -- it pulls in mclib.h / mover.h / controlgui.h via
// quote-includes that are not on the GameOS translation unit's include path.
// Instead the game side (missiongui.cpp) exposes three thin extern-C shims that
// drive the MissionInterfaceManager pause flags. isPaused() gates scenarioTime
// and all unit/sensor/collision updates (code/mission.cpp:531), so freezing the
// pause makes every animated source constant -> byte-deterministic capture.
extern "C" {
    // Returns packed (bPaused<<1 | bPausedWithoutMenu), or -1 if no mission
    // interface instance exists yet.
    int  mc2VisualCaptureGetPauseState();
    // Freeze (1) / unfreeze (0) the sim, menu-less, no sound, no HUD overlay.
    void mc2VisualCaptureSetPaused(int paused);
    // Restore the exact pre-sweep pause flag pair captured above.
    void mc2VisualCaptureRestorePauseState(int packed);
    void mc2VisualCaptureOverview(void* camera, int on);
    // MC2_CAPTURE_FOCUS: nth live player-team mech position (code/sim_identity.cpp).
    int  mc2CaptureFocusMech(int n, float* xyz);
    int  mc2CaptureFocusMechEx(int n, int sel, float* xyz, int* id, int* team, char* name, int* total, int* contact);
    void mc2CaptureFocusSetShowMovers(int on);
    // CAPTURE-FREEZE-AT-TRIGGER: the mover/gait/sway freeze (code/missiongui_uicmd_fixture.cpp). The sweep engages it AT the trigger
    // tick, so it can never stop the sim clock before the trigger the way a render-frame `freeze_movers on 400` did.
    int  mc2FreezeMoversActive();
    void mc2FreezeMoversSet(int on, long atFrame);
}

// SIM-IDENTITY-HASH-1: per-capture world-state hash. Dependency-free prototype
// header, same layering reason as the pause shims above -- the collector in
// code/sim_identity.cpp is what includes objmgr.h / mover.h / appear.h.
#include "../../code/sim_identity.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()
#include "Gates/render_options.h"
#include "mc2fmt.h"

// Global-scope game-quit flag (code/mechcmd2.cpp etc.); the mission main loop polls it
// and calls gos_TerminateApplication(). Declared here so MC2_VISUAL_CAPTURE_EXIT_AFTER
// can request a clean shutdown after the bookmark sweep.
extern bool quitGame;

namespace {

// ---------------------------------------------------------------------------
// Deterministic PNG writer (8-bit RGB, Sub/Up row filter, zlib level 1).
// ---------------------------------------------------------------------------

uint32_t crc32_buf(const unsigned char* p, size_t n, uint32_t crc) {
    // Built once by a function-local static: two PNG writers at the same time (F12 and a capture) never see a half-filled table.
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    crc ^= 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i)
        crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

void put_u32_be(std::vector<unsigned char>& out, uint32_t v) {
    out.push_back(static_cast<unsigned char>((v >> 24)));
    out.push_back(static_cast<unsigned char>((v >> 16)));
    out.push_back(static_cast<unsigned char>((v >> 8)));
    out.push_back(static_cast<unsigned char>((v)));
}

void write_chunk(std::vector<unsigned char>& out, const char tag[4],
                 const unsigned char* data, size_t len) {
    put_u32_be(out, static_cast<uint32_t>(len));
    size_t start = out.size();
    out.insert(out.end(), tag, tag + 4);
    if (len) out.insert(out.end(), data, data + len);
    uint32_t crc = crc32_buf(out.data() + start, 4 + len, 0);
    put_u32_be(out, crc);
}

// Write an 8-bit RGB PNG. `rgb` is row-major, top-to-bottom, w*h*3 bytes.
bool write_png_rgb(mc2::czstring path, int w, int h,
                   const std::vector<unsigned char>& rgb, bool exclusive = false) {
    // Filtered scanline stream: one filter for all rows, Sub (1) or Up (2), whichever
    // leaves the smaller sum of absolute residuals (deterministic; ties go to Up).
    // The rows are cut into kBands fixed bands; each band is filtered and deflated on its own
    // thread as a raw deflate stream ending in a sync flush (the last one in a final block), and
    // the bands are joined in row order, so the bytes never depend on thread timing.
    const size_t stride = static_cast<size_t>(w) * 3;
    constexpr int kBands = 4;
    const int bandRows = (h + kBands - 1) / kBands;
    struct Band {
        int y0 = 0, y1 = 0;
        uint64_t costSub = 0, costUp = 0;
        std::vector<unsigned char> z;
        uLong adler = 1;
        bool ok = true;
    };
    Band bands[kBands];
    for (int b = 0; b < kBands; ++b) {
        bands[b].y0 = std::min(h, b * bandRows);
        bands[b].y1 = std::min(h, (b + 1) * bandRows);
    }
    auto runBands = [&](auto&& fn) {
        std::thread workers[kBands - 1];
        bool started[kBands - 1] = {};
        for (int b = 1; b < kBands; ++b) {
            try {
                workers[b - 1] = std::thread([&fn, b] { fn(b); });
                started[b - 1] = true;
            } catch (const std::system_error&) {
                fn(b);   // no thread to be had: run this band here, same bytes
            }
        }
        fn(0);
        for (int b = 1; b < kBands; ++b)
            if (started[b - 1]) workers[b - 1].join();
    };
    auto resid = [](unsigned char cur, unsigned char pred) {
        const int d = static_cast<int>(static_cast<unsigned char>(cur - pred));
        return d < 128 ? d : 256 - d;
    };
    runBands([&](int b) {
        Band& bd = bands[b];
        for (int y = bd.y0; y < bd.y1; y += 8) {   // every 8th row is enough to pick the filter
            const unsigned char* row = rgb.data() + static_cast<size_t>(y) * stride;
            const unsigned char* prev = y ? row - stride : nullptr;
            for (size_t i = 0; i < stride; ++i) {
                bd.costSub += resid(row[i], i >= 3 ? row[i - 3] : 0);
                bd.costUp += resid(row[i], prev ? prev[i] : 0);
            }
        }
    });
    uint64_t costSub = 0, costUp = 0;
    for (const Band& bd : bands) { costSub += bd.costSub; costUp += bd.costUp; }
    const bool useSub = costSub < costUp;
    runBands([&](int b) {
        Band& bd = bands[b];
        const size_t rows = static_cast<size_t>(bd.y1 - bd.y0);
        std::vector<unsigned char> raw(rows * (1 + stride));
        for (int y = bd.y0; y < bd.y1; ++y) {
            const unsigned char* row = rgb.data() + static_cast<size_t>(y) * stride;
            const unsigned char* prev = y ? row - stride : nullptr;
            unsigned char* dst = raw.data() + static_cast<size_t>(y - bd.y0) * (1 + stride);
            dst[0] = useSub ? 1 : 2;
            ++dst;
            for (size_t i = 0; i < stride; ++i) {
                const unsigned char pred = useSub ? (i >= 3 ? row[i - 3] : 0) : (prev ? prev[i] : 0);
                dst[i] = static_cast<unsigned char>(row[i] - pred);
            }
        }
        bd.adler = adler32(1L, raw.data(), static_cast<uInt>(raw.size()));
        z_stream zs{};
        if (deflateInit2(&zs, 1, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) { bd.ok = false; return; }
        bd.z.resize(deflateBound(&zs, static_cast<uLong>(raw.size())) + 16);
        zs.next_in = raw.data();
        zs.avail_in = static_cast<uInt>(raw.size());
        zs.next_out = bd.z.data();
        zs.avail_out = static_cast<uInt>(bd.z.size());
        const int rc = deflate(&zs, b == kBands - 1 ? Z_FINISH : Z_SYNC_FLUSH);
        bd.ok = (b == kBands - 1 ? rc == Z_STREAM_END : rc == Z_OK) && zs.avail_in == 0 && zs.avail_out != 0;
        bd.z.resize(zs.total_out);
        deflateEnd(&zs);
    });
    for (const Band& bd : bands) {
        if (!bd.ok) {
            mc2::fmt::print_err("visual capture: ERROR deflate failed for {}\n", mc2::fmt::safe(path));
            return false;
        }
    }
    // zlib stream: header (CM=8, CINFO=7, fastest), the band streams, Adler-32 of the whole raw stream.
    std::vector<unsigned char> idat;
    idat.push_back(0x78);
    idat.push_back(0x01);
    uLong adler = 1;
    for (int b = 0; b < kBands; ++b) {
        idat.insert(idat.end(), bands[b].z.begin(), bands[b].z.end());
        const size_t rows = static_cast<size_t>(bands[b].y1 - bands[b].y0);
        adler = adler32_combine(adler, bands[b].adler, static_cast<z_off_t>(rows * (1 + stride)));
    }
    put_u32_be(idat, static_cast<uint32_t>(adler));

    std::vector<unsigned char> out;
    const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    out.insert(out.end(), sig, sig + 8);

    unsigned char ihdr[13];
    ihdr[0] = static_cast<unsigned char>((w >> 24)); ihdr[1] = static_cast<unsigned char>((w >> 16));
    ihdr[2] = static_cast<unsigned char>((w >> 8));  ihdr[3] = static_cast<unsigned char>((w));
    ihdr[4] = static_cast<unsigned char>((h >> 24)); ihdr[5] = static_cast<unsigned char>((h >> 16));
    ihdr[6] = static_cast<unsigned char>((h >> 8));  ihdr[7] = static_cast<unsigned char>((h));
    ihdr[8] = 8;    // bit depth
    ihdr[9] = 2;    // color type RGB
    ihdr[10] = 0;   // compression
    ihdr[11] = 0;   // filter
    ihdr[12] = 0;   // interlace
    write_chunk(out, "IHDR", ihdr, sizeof(ihdr));
    write_chunk(out, "IDAT", idat.data(), idat.size());
    write_chunk(out, "IEND", nullptr, 0);

#ifdef _WIN32
    // A player's picture: the UTF-8 path opened through the wide API, so a non-ASCII user folder works under any code page.
    FILE* f = exclusive ? _wfopen(mc2::player_screenshot::pathFromUtf8(path).c_str(), L"wbx") : fopen(path, "wb");
#else
    FILE* f = fopen(path, exclusive ? "wbx" : "wb");   // "x": fails when the name exists, so a player's picture never replaces a file
#endif
    if (!f) {
        const int openError = errno;   // EEXIST tells the caller the name was taken
        mc2::fmt::print_err("[VISUAL_CAPTURE v1] ERROR fopen {}\n", mc2::fmt::safe(path));
        errno = openError;
        return false;
    }
    const bool written = fwrite(out.data(), 1, out.size(), f) == out.size();
    const bool closed = fclose(f) == 0;   // a full disk shows here
    if (!written || !closed)
        mc2::fmt::print_err("[VISUAL_CAPTURE v1] ERROR write {}\n", mc2::fmt::safe(path));
    return written && closed;
}

// ---------------------------------------------------------------------------
// Capture tuple sidecar JSON.
// ---------------------------------------------------------------------------
void json_escape(std::string_view s, std::string& out) {
    for (char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (c == '\n') { out += "\\n"; }
        else out.push_back(c);
    }
}

// Sorted list of MC2_* env var NAMES currently set (the gate-env set).
void collect_gate_env(std::vector<std::string>& names) {
    auto e = mc2::platform::ProcessEnvironment();
    for (; e && *e; ++e) {
        const char* eq = strchr(*e, '=');
        if (!eq) continue;
        size_t nlen = static_cast<size_t>((eq - *e));
        if (nlen >= 4 && strncmp(*e, "MC2_", 4) == 0)
            names.emplace_back(*e, nlen);
    }
    std::sort(names.begin(), names.end());
}

// VK-FIRST-BOOKMARK-POSE-1: the pose the just-rendered frame actually used,
// stashed each settle frame BEFORE the per-settle re-apply and emitted into the
// sidecar (see onPostRenderFrame). File-scope so write_sidecar can read it.
glm::vec3 g_renderedPos{0, 0, 0};
float g_renderedProj = 0.0f;
float g_renderedRot  = 0.0f;
float g_renderedAlt  = 0.0f;
// MC2_CAPTURE_FOCUS=mech[:N]: capture/dev knob. Read once; unset => off (one bool test per pose).
// The sim is frozen during the sweep so the resolved mover position is stable.
struct FocusState {
    bool parsed = false;
    bool requested = false;
    int  index = 0;
    float zoom = 200.0f;
    bool found = false;
    float pos[3] = {0, 0, 0};
    bool logged = false;
    int  walk = -1;          // -1 = single mech:N; 0 = player team, 1 = other teams, 2 = any (mech:home|enemy|all walk: bookmark k frames mech k)
    int  id = -1, team = -1, total = 0, contact = 0;
    bool fog = false;        // "mech:all,fog": walk WITHOUT the ShowMovers override, so fogged enemies are labelled and not drawn
    char name[64] = {0};
} g_focus;


struct VkCaptureReq { bool pending = false; std::string png; int w = 0, h = 0; unsigned long long frame = 0; unsigned heldFrames = 0; };
// A requested bookmark capture is delivered by a later present readback. The sweep holds the camera on that bookmark until it is delivered (or this
// many frames passed with no readback), so whichever readback serves the request shows the bookmark's pose, never the next bookmark's.
constexpr unsigned kMaxCaptureHold = 600;
VkCaptureReq g_vkReq;
const char* g_readbackSource = "vk_present";   // VK-VISUAL-CAPTURE-1: sidecar "readback_source"

void write_sidecar(const std::string& jsonPath, std::string_view mission,
                   std::string_view label, unsigned int frame,
                   int w, int h, long triggerFrame, bool deterministic) {
    FILE* f = fopen(jsonPath.c_str(), "wb");
    if (!f) {
        mc2::fmt::print_err("[VISUAL_CAPTURE v1] ERROR fopen {}\n", jsonPath.c_str());
        return;
    }
    std::vector<std::string> gateEnv;
    collect_gate_env(gateEnv);

    std::string esc;
    std::string buf;
    buf += "{\n";
    buf += "  \"build\": {";
    buf += " \"sha\": \""; esc.clear(); json_escape(MC2_BUILD_GIT_SHA, esc); buf += esc; buf += "\",";
    buf += " \"dirty\": "; buf += (MC2_BUILD_GIT_DIRTY ? "true" : "false"); buf += ",";
    buf += " \"branch\": \""; esc.clear(); json_escape(MC2_BUILD_GIT_BRANCH, esc); buf += esc; buf += "\" },\n";
    buf += "  \"mission\": \""; esc.clear(); json_escape(mission, esc); buf += esc; buf += "\",\n";
    buf += "  \"label\": \""; esc.clear(); json_escape(label, esc); buf += esc; buf += "\",\n";
    char num[64];
    mc2::fmt::to_buf(num, "  \"frame\": {:d},\n", mc2::fmt::as_u32(frame)); buf += num;
    mc2::fmt::to_buf(num, "  \"trigger_frame\": {:d},\n", mc2::fmt::as_i32(triggerFrame)); buf += num;
    // CAPTURE-DETERMINISM-1: `frame` above is the RENDER frame counter
    // (g_mc2FrameCounter, gameosmain.cpp) -- the counter the sweep triggers on.
    // The SIM advances on a separate counter (g_fixedSimFrame, advanced only on
    // frames where the fixed step actually ran). The two are NOT locked: frames
    // rendered while the sim is paused/loading do not advance the sim. Two runs
    // can therefore reach render frame N having executed a DIFFERENT number of
    // sim steps, i.e. genuinely different sim states, while every other field
    // here matches. Record it so that divergence is visible in the artifact
    // instead of being invisible behind a matching `frame` + `deterministic`.
    mc2::fmt::to_buf(num, "  \"sim_frame\": {:d},\n", mc2::fmt::as_i32(static_cast<long>((SmokeMode::fixedClockSeconds() * 30.0 + 0.5)))); buf += num;
    buf += "  \"deterministic\": "; buf += (deterministic ? "true" : "false"); buf += ",\n";
    mc2::fmt::to_buf(num, "  \"seed\": {:d},\n", mc2::fmt::as_u32(static_cast<unsigned>(SmokeMode::state().seed))); buf += num;
    buf += "  \"preset\": \""; esc.clear();
    json_escape(SmokeMode::state().profile, esc); buf += esc; buf += "\",\n";
    mc2::fmt::to_buf(num, "  \"width\": {:d},\n", mc2::fmt::as_i32(w)); buf += num;
    mc2::fmt::to_buf(num, "  \"height\": {:d},\n", mc2::fmt::as_i32(h)); buf += num;
    buf += "  \"readback_source\": \""; buf += g_readbackSource; buf += "\",\n";
    // The backend that DREW this frame, not the one requested: a harness has to tell a GL frame from a Vulkan frame
    // (a Vulkan context that fails to start now exits the process).
    buf += "  \"backend\": \""; buf += "vulkan"; buf += "\",\n";
    // VK-FIRST-BOOKMARK-POSE-1: record the ACTUAL camera pose the JUST-RENDERED
    // frame used (stashed at the rendered_pose_matches point, BEFORE the per-settle
    // re-apply -- so it reflects what update()+render produced, not the value we
    // then re-assert). This is the load-bearing signal the sidecar previously
    // lacked (it only carried the bookmark LABEL, not where the camera really was):
    // it machine-verifies bookmark #1 captured at its named pose rather than the
    // scripted intro pose.
    mc2::fmt::to_buf(num, "  \"cap_pos\": [{:.3f}, {:.3f}, {:.3f}],\n", g_renderedPos.x, g_renderedPos.y, g_renderedPos.z); buf += num;
    mc2::fmt::to_buf(num, "  \"cap_proj\": {:.3f},\n", g_renderedProj); buf += num;
    mc2::fmt::to_buf(num, "  \"cap_rot\": {:.3f},\n", g_renderedRot); buf += num;
    mc2::fmt::to_buf(num, "  \"cap_alt\": {:.3f},\n", g_renderedAlt); buf += num;
    if (g_focus.requested) {
        char fnum[256];
        // Focus target + resolved position (found=false: no live player mech, pose left as bookmarked).
        mc2::fmt::to_buf(fnum, "  \"focus\": {{\"target\": \"mech:{:d}\", \"found\": {}, \"pos\": [{:.3f}, {:.3f}, {:.3f}], \"zoom\": {:.1f}}},\n", mc2::fmt::as_i32(g_focus.index), mc2::fmt::safe(g_focus.found ? "true" : "false"), g_focus.pos[0], g_focus.pos[1], g_focus.pos[2], g_focus.zoom); buf += fnum;
        if (g_focus.walk >= 0) {
            mc2::fmt::to_buf(fnum, "  \"focus_walk\": {{\"mode\": \"{}\", \"index\": {:d}, \"total\": {:d}, \"id\": {:d}, \"team\": {:d}, \"contact\": \"{}\", \"name\": \"{}\"}},\n", mc2::fmt::safe(g_focus.walk == 0 ? "home" : g_focus.walk == 1 ? "enemy" : "all"), mc2::fmt::as_i32(g_focus.index), mc2::fmt::as_i32(g_focus.total), mc2::fmt::as_i32(g_focus.id), mc2::fmt::as_i32(g_focus.team), mc2::fmt::safe(g_focus.contact == 0 ? "home" : g_focus.contact == 1 ? "visual" : g_focus.contact == 2 ? "fogged" : "override"), mc2::fmt::safe(g_focus.name)); buf += fnum;
        }
    }
    // The render options the engine ran with (options.cfg plus MC2_OPTIONS_OVERRIDE): two captures are only comparable when these match.
    buf += "  \"render_options\": "; buf += mc2::options::toJson(mc2::options::current()); buf += ",\n";
    buf += "  \"gate_env\": [";
    for (size_t i = 0; i < gateEnv.size(); ++i) {
        if (i) buf += ", ";
        buf += "\""; esc.clear(); json_escape(gateEnv[i], esc); buf += esc; buf += "\"";
    }
    buf += "]";

    // SIM-IDENTITY-HASH-1: the world-state hash for THIS capture.
    //
    // This is the sim half of the identity the parity harness grades on. The
    // pixel sha answers "do these two frames look the same"; this answers "were
    // these two frames even drawn from the same world". Two arms whose worlds
    // differ are not comparable, and scripts/sim_identity.py turns that into an
    // explicit UNGRADED verdict rather than a pass.
    //
    // The sweep has already called mc2VisualCaptureSetPaused(1) by the time a
    // bookmark is written, so the sim is FROZEN here -- the hash describes a
    // stationary world, not one being sampled mid-step.
    //
    // Heap, not stack: a few hundred movers at ~200 bytes each would be a
    // quarter-megabyte stack frame. A zero return means "emit nothing" -- an
    // absent block reads as "not recorded", a truncated one would read as valid.
    {
        std::vector<char> sib(512 * 1024);
        const double clockSec = SmokeMode::fixedClockSeconds();
        const int wrote = mc2SimIdentityWriteJson(
            sib.data(), static_cast<int>(sib.size()), clockSec,
            static_cast<long>((clockSec * 30.0 + 0.5)));
        if (wrote > 0) {
            buf += ",\n";
            buf += sib.data();
        }
    }
    buf += "\n}\n";
    fwrite(buf.data(), 1, buf.size(), f);
    fclose(f);
}

// ---------------------------------------------------------------------------
// Shared capture op: PNG + sidecar with deterministic <dir>/<base>.{png,json}.
// ---------------------------------------------------------------------------
void capture_to(std::string_view dir, std::string_view base,
                std::string_view mission, std::string_view label,
                unsigned int frame, int w, int h,
                long triggerFrame, bool deterministic) {
    std::string png = std::string(dir).append("/").append(base).append(".png");
    std::string js  = std::string(dir).append("/").append(base).append(".json");
    {
        // VK-VISUAL-CAPTURE-1: defer the PNG to this frame's VK present
        // readback (vkCaptureDeliver). Sidecar now: it snapshots per-frame
        // globals (rendered pose) that the next bookmark would overwrite.
        g_readbackSource = "vk_present";
        write_sidecar(js, mission, label, frame, w, h, triggerFrame, deterministic);
        g_vkReq.pending = true;
        g_vkReq.heldFrames = 0;
        g_vkReq.frame = frame;   // the sidecar frame
        g_vkReq.png = png;
        g_vkReq.w = w; g_vkReq.h = h;
        mc2::fmt::print_err("[VISUAL_CAPTURE v1] VK readback requested {} ({:d}x{:d})\n", png.c_str(), mc2::fmt::as_i32(w), mc2::fmt::as_i32(h));
        return;
    }
    // There is no GL readback arm any more: a run on the GL opt-out writes no capture.
    mc2::fmt::print_err("[VISUAL_CAPTURE v1] refused {}: the capture reads the Vulkan present image and the Vulkan backend is not drawing\n", png.c_str());
}

// ---------------------------------------------------------------------------
// Bookmark file (tiny hand-rolled JSON reader; schema owner doc section 2.1).
// ---------------------------------------------------------------------------
struct Bookmark {
    std::string name;
    float pos[3] = {0, 0, 0};
    float rot = 0.0f;       // cameraRotation (deg)
    float proj = 30.0f;     // projectionAngle (deg)
    float alt = 1200.0f;    // camera altitude
    bool hasPos = false;
    int preset = -1;        // Camera::applyPreset index (fov + matched altitude/pitch); -1 = stock framing untouched
};

// Read a JSON number array "[a, b, c]" starting at *p (after the key); returns
// count parsed, advances *pp past the closing bracket.
int read_num_array(mc2::czstring p, const char** pp, float* out, int maxN) {
    while (*p && *p != '[') ++p;
    if (*p != '[') { *pp = p; return 0; }
    ++p;
    int n = 0;
    while (*p && *p != ']') {
        while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\t' || *p == '\r') ++p;
        if (*p == ']') break;
        char* end = nullptr;
        float v = static_cast<float>(strtod(p, &end));
        if (end == p) break;
        if (n < maxN) out[n] = v;
        ++n;
        p = end;
    }
    if (*p == ']') ++p;
    *pp = p;
    return n;
}

std::optional<float> read_scalar(mc2::czstring obj, mc2::czstring key) {
    std::string pat = std::string(R"(")") + key + R"(")";
    const char* k = strstr(obj, pat.c_str());
    if (!k) return std::nullopt;
    k += pat.size();
    while (*k && *k != ':') ++k;
    if (*k != ':') return std::nullopt;
    ++k;
    char* end = nullptr;
    float v = static_cast<float>(strtod(k, &end));
    if (end == k) return std::nullopt;
    return v;
}

// Bookmark file key "triggerSimFrame": fire the sweep at this fixed-clock sim frame instead of a render frame. Render frames include
// loading, so two launches reach render frame N at different mission times; an A/B needs the same sim frame.
long g_triggerSimFrame = 0;

bool load_bookmarks(mc2::czstring path, std::string& missionOut,
                    std::vector<Bookmark>& out) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::string txt(static_cast<size_t>(len), '\0');
    size_t rd = fread(&txt[0], 1, static_cast<size_t>(len), f);
    fclose(f);
    txt.resize(rd);

    if (const size_t key = txt.find("\"triggerSimFrame\""); key != std::string::npos)
        if (const size_t colon = txt.find(':', key); colon != std::string::npos)
            g_triggerSimFrame = strtol(txt.c_str() + colon + 1, nullptr, 10);

    // mission
    const char* m = strstr(txt.c_str(), "\"mission\"");
    if (m) {
        m = strchr(m, ':');
        if (m) { m = strchr(m, '"'); if (m) { ++m; const char* e = strchr(m, '"');
                 if (e) missionOut.assign(m, e); } }
    }

    // Iterate bookmark objects: find each "name" within the bookmarks array.
    const char* arr = strstr(txt.c_str(), "\"bookmarks\"");
    if (!arr) return false;
    const char* p = arr;
    while ((p = strstr(p, "\"name\"")) != nullptr) {
        Bookmark b;
        const char* k = strchr(p, ':');
        if (k) { k = strchr(k, '"'); if (k) { ++k; const char* e = strchr(k, '"');
                 if (e) b.name.assign(k, e); } }
        // Bookmark objects are flat (scalars and arrays). Include keys before
        // "name": sorted JSON puts "alt" first, otherwise zoom silently falls
        // back to 1200 or reads the following bookmark's altitude.
        const char* begin = p;
        while (begin > txt.c_str() && *begin != '{') --begin;
        const char* end = strchr(p, '}');
        std::string obj(begin, end ? static_cast<size_t>(end - begin + 1) : strlen(begin));
        const char* pos = strstr(obj.c_str(), "\"pos\"");
        if (pos) {
            const char* after = nullptr;
            float v[3] = {0, 0, 0};
            if (read_num_array(pos, &after, v, 3) >= 2) {
                b.pos[0] = v[0]; b.pos[1] = v[1]; b.pos[2] = v[2];
                b.hasPos = true;
            }
        }
        if (const auto v = read_scalar(obj.c_str(), "rot")) b.rot = *v;
        if (const auto v = read_scalar(obj.c_str(), "proj")) b.proj = *v;
        if (const auto v = read_scalar(obj.c_str(), "alt")) b.alt = *v;
        if (const auto v = read_scalar(obj.c_str(), "preset")) {
            b.preset = static_cast<int>(*v);
            b.alt *= Camera::presetAltScale(b.preset);
            b.proj += Camera::presetPitchDelta(b.preset);
        }
        out.push_back(b);
        p += 6;
    }
    return !out.empty();
}

// ---------------------------------------------------------------------------
// Capture-primitive state (MC2_VISUAL_CAPTURE_FRAME / _DIR).
// ---------------------------------------------------------------------------
struct CaptureCfg {
    bool parsed = false;
    long frame = -1;
    const char* dir = nullptr;
    bool done = false;
};
CaptureCfg g_cap;

// ---------------------------------------------------------------------------
// Bookmark-replay state machine. Driven once per frame.
// ---------------------------------------------------------------------------
struct ReplayState {
    bool parsed = false;
    const char* path = nullptr;     // null => feature off
    bool loaded = false;
    bool finished = false;
    int settleFrames = 30;
    std::string mission;
    std::string dir;                // capture dir (reuses MC2_VISUAL_CAPTURE_DIR)
    std::vector<Bookmark> marks;
    size_t idx = 0;
    int settleCount = 0;
    int extendCount = 0;        // pose-verify bounded extra-settle budget used
    bool teleported = false;
    // CAPTURE-LIVE-CLOCK: per-bookmark live settle (MC2_VISUAL_LIVE_SETTLE_SEC > 0): the sim runs
    // for liveSec sim-seconds at the bookmark pose before the freeze + normal settle + capture.
    double liveSec = 0.0;
    bool liveRunning = false;
    double liveStart = 0.0;
    int liveFrames = 0;
    long triggerFrame = 120;       // sweep fires at this fixed frame
    bool triggered = false;         // sweep has begun (sim frozen)
    // Saved camera pose for restore after the sweep.
    bool saved = false;
    glm::vec3 savePos;
    glm::vec3 saveRot;
    float saveAlt = 1200.0f;        // cameraAltitude (getRotation drops z=0)
    // Saved pre-sweep mission pause flags (restored verbatim).
    bool pauseStateSaved = false;
    int savePauseState = 0;
    // The sim never reached the trigger tick and the stall fallback captured anyway: every pose of this sweep is at an arbitrary
    // tick, so its sidecar must say deterministic=false (the harness fails the capture on it).
    bool simStalled = false;
    // The sweep engaged the mover freeze itself (it was not already active), so it thaws it again when the sweep ends.
    bool freezeBySweep = false;
};
ReplayState g_replay;

// MC2_VISUAL_CAPTURE_FRAME as the old reader saw it: unset -> -1, set -> atol() (empty -> 0).
static long captureFrameEnv() {
    if (!mc2::gate::isSet<"MC2_VISUAL_CAPTURE_FRAME">()) return -1L;
    return mc2::gate::isNonEmpty<"MC2_VISUAL_CAPTURE_FRAME">() ? static_cast<long>(mc2::gate::get<"MC2_VISUAL_CAPTURE_FRAME">()) : 0L;
}

void parse_capture_cfg() {
    if (g_cap.parsed) return;
    g_cap.parsed = true;
    // Unset -> -1 (no capture); set-but-empty -> 0, exactly the atol() of the old reader.
    g_cap.frame = captureFrameEnv();
    static const std::string s_capDir = mc2::gate::str<"MC2_VISUAL_CAPTURE_DIR">();   // "" when unset or empty
    g_cap.dir = mc2::gate::isSet<"MC2_VISUAL_CAPTURE_DIR">() ? s_capDir.c_str() : nullptr;
    static bool initLineDone = false;
    if (!initLineDone && g_cap.frame >= 0 && g_cap.dir) {
        initLineDone = true;
        mc2::fmt::print_err("[VISUAL_CAPTURE v1] init frame={:d} dir={}\n", mc2::fmt::as_i32(g_cap.frame), mc2::fmt::safe(g_cap.dir));
    }
}

void parse_replay_cfg() {
    if (g_replay.parsed) return;
    g_replay.parsed = true;
    static const std::string s_replayPath = mc2::gate::str<"MC2_VISUAL_BOOKMARK_CAPTURE">();   // "" when unset or empty
    g_replay.path = mc2::gate::isSet<"MC2_VISUAL_BOOKMARK_CAPTURE">() ? s_replayPath.c_str() : nullptr;
    if (!g_replay.path) return;
    { long s = mc2::gate::get<"MC2_VISUAL_SETTLE">(); if (s > 0) g_replay.settleFrames = static_cast<int>(s); }
    { double ls = static_cast<double>(mc2::gate::get<"MC2_VISUAL_LIVE_SETTLE_SEC">()); if (ls > 0.0) g_replay.liveSec = ls; }
    g_replay.dir = mc2::gate::isSet<"MC2_VISUAL_CAPTURE_DIR">() ? mc2::gate::str<"MC2_VISUAL_CAPTURE_DIR">() : std::string(".");
    // Reuse MC2_VISUAL_CAPTURE_FRAME as the deterministic sweep-trigger frame
    // (default 120). Both runs trigger the freeze+sweep at the same frame so
    // scenarioTime is frozen at an identical value across runs.
    if (mc2::gate::isSet<"MC2_VISUAL_CAPTURE_FRAME">()) { long t = captureFrameEnv(); if (t >= 0) g_replay.triggerFrame = t; }
    mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] bookmark-replay init path={} settle={:d} triggerFrame={:d} dir={}\n", mc2::fmt::safe(g_replay.path), mc2::fmt::as_i32(g_replay.settleFrames), mc2::fmt::as_i32(g_replay.triggerFrame), g_replay.dir.c_str());
}

void parse_focus() {
    if (g_focus.parsed) return;
    g_focus.parsed = true;
    if (!mc2::gate::isSet<"MC2_CAPTURE_FOCUS">()) return;
    const std::string spec = mc2::gate::str<"MC2_CAPTURE_FOCUS">();
    if (spec.compare(0, 4, "mech") != 0) return;
    if (spec.size() > 4) {
        if (spec[4] != ':') return;
        std::string argStr = spec.substr(5);
        if (argStr.size() > 4 && argStr.compare(argStr.size() - 4, 4, ",fog") == 0) { g_focus.fog = true; argStr.resize(argStr.size() - 4); }
        const char* arg = argStr.c_str();
        if (!std::strcmp(arg, "home")) g_focus.walk = 0;
        else if (!std::strcmp(arg, "enemy")) g_focus.walk = 1;
        else if (!std::strcmp(arg, "all")) g_focus.walk = 2;
        else {
            g_focus.index = std::atoi(arg);
            g_focus.index = std::max(g_focus.index, 0);
        }
    }
    g_focus.zoom = static_cast<float>(mc2::gate::get<"MC2_CAPTURE_FOCUS_ZOOM">());
    g_focus.requested = true;
    // The walk frames enemies, which the stock fog-of-war render gate hides unless ShowMovers is set
    // (MC2_FORCE_ALL_VISIBLE does not reach that gate). Capture tool only; ",fog" opts out.
    if (g_focus.walk >= 0) mc2CaptureFocusSetShowMovers(g_focus.fog ? 0 : 1);
}

void apply_bookmark(const Bookmark& b0) {
    if (!eye) return;
    parse_focus();
    Bookmark b = b0;
    // The owner's 28000/85 pose is Tactical Overview, above the gameplay cap.
    // Enter the real mode so its ceiling and coverage tint match the owner run.
    mc2VisualCaptureOverview(eye, b.alt == 28000.0f && b.proj == 85.0f);
    if (g_focus.requested) {
        char fnum[256];
        if (g_focus.walk >= 0) {
            g_focus.index = static_cast<int>(g_replay.idx);
            g_focus.name[0] = 0; g_focus.id = -1; g_focus.team = -1;
            g_focus.found = mc2CaptureFocusMechEx(g_focus.index, g_focus.walk, g_focus.pos, &g_focus.id, &g_focus.team, g_focus.name, &g_focus.total, &g_focus.contact) != 0;
        } else {
            g_focus.found = mc2CaptureFocusMech(g_focus.index, g_focus.pos) != 0;
        }
        if (g_focus.found) {
            b.pos[0] = g_focus.pos[0]; b.pos[1] = g_focus.pos[1]; b.pos[2] = g_focus.pos[2];
            b.hasPos = true;
            b.alt = g_focus.zoom;
        }
        if (!g_focus.logged && mc2_diag::tagRequested("CAPTURE_FOCUS")) {
            g_focus.logged = true;
            mc2::fmt::print_err("[CAPTURE_FOCUS v1] mech:{:d} found={:d} pos={:.1f},{:.1f},{:.1f} zoom={:.1f}\n", mc2::fmt::as_i32(g_focus.index), mc2::fmt::as_i32(g_focus.found ? 1 : 0), g_focus.pos[0], g_focus.pos[1], g_focus.pos[2], g_focus.zoom);
        }
    }
    if (b.hasPos) {
        glm::vec3 p;
        p.x = b.pos[0]; p.y = b.pos[1]; p.z = b.pos[2];
        eye->setPosition(p, false);   // hard set, no swoop
    }
    glm::vec3 rot;
    rot.x = b.proj;   // projectionAngle
    rot.y = b.rot;    // cameraRotation
    rot.z = b.alt;    // altitude (setRotation writes cameraAltitude = rot.z)
    eye->setRotation(rot);
    if (b.preset >= 0) {
        eye->setFieldOfView(Camera::presetFov(b.preset));
        eye->cosHalfFOV = cosf(Camera::presetFov(b.preset) * 0.7071f * DEGREES_TO_RADS);   // the view-cone cull follows the lens
    }
    // VK-FIRST-BOOKMARK-POSE-1: the hard setPosition/setRotation above does NOT
    // clear the intro-swoop goal or the object-tracking target, so the NEXT
    // eye->update() (which runs every frame during the frozen sweep) would drag
    // the camera back toward the scripted intro pose -- deterministically
    // stomping the FIRST bookmark while the intro goal is still draining. Pin
    // every scripted override to the just-applied pose so update() is a no-op.
    eye->freezeScriptedCameraForCapture();
}

// VK-FIRST-BOOKMARK-POSE-1: does the camera's CURRENTLY-RENDERED pose match the
// bookmark within epsilon? Called at post-render BEFORE the per-settle re-apply,
// so `eye` still reflects the pose this frame's update()+render actually used.
// getPosition() is the ground-focus point (x,y load-bearing; z is terrain-driven
// so it is not compared). Rotation compares projectionAngle/cameraRotation and
// altitude. Generous epsilons: this is a "did a scripted writer yank us away"
// guard, not a bit-exact check.
bool rendered_pose_matches(const Bookmark& b) {
    if (!eye) return true;
    if (b.hasPos) {
        glm::vec3 p = eye->getPosition();
        if (fabsf(p.x - b.pos[0]) > 2.0f) return false;
        if (fabsf(p.y - b.pos[1]) > 2.0f) return false;
    }
    glm::vec3 rot = eye->getRotation();   // x=proj, y=cameraRotation, z=0
    if (fabsf(rot.x - b.proj) > 0.5f) return false;
    // cameraRotation wraps at 360; compare on the circle.
    float dr = fabsf(rot.y - b.rot);
    if (dr > 180.0f) dr = 360.0f - dr;
    if (dr > 0.5f) return false;
    // NOTE: altitude is deliberately NOT hard-checked. The engine legitimately
    // clamps cameraAltitude to a per-projection-angle max (gamecam.cpp), so a
    // bookmark requesting an unreachable altitude captures at the clamped value
    // -- that is correct, not a scripted-pose stomp. Position (x,y) + projection
    // angle + cameraRotation uniquely identify the "yanked to the wrong pose"
    // failure this guard exists to catch (the SW-corner intro pose differs in
    // all of x, y, and proj). cap_alt is still recorded in the sidecar to eyeball.
    return true;
}

// Restore the full pre-sweep camera pose. Camera::getRotation() leaves z=0
// (it never copies cameraAltitude), so setRotation(saveRot) alone would clamp
// altitude to AltitudeMinimum. We carry the saved cameraAltitude in rot.z so
// setRotation restores it exactly. cameraAltitude is a public member of Camera.
void restore_camera_pose() {
    if (!eye || !g_replay.saved) return;
    mc2VisualCaptureOverview(eye, 0);
    eye->setPosition(g_replay.savePos, false);
    glm::vec3 rot = g_replay.saveRot;   // x=projectionAngle, y=cameraRotation
    rot.z = g_replay.saveAlt;                 // restore altitude (was 0 in saveRot)
    eye->setRotation(rot);
}

}  // namespace

// ---------------------------------------------------------------------------
// FRAME-SEQUENCE: MC2_CAMERA_PARK="x,y,rot,proj,alt@F>x1,y1,rot1,proj1,alt1+N" with MC2_VISUAL_CAPTURE_DIR
// (and no bookmark file) writes N+1 PNGs seq_0000.png.. of the LIVE sim (units keep moving) while the camera
// pans linearly from the park pose to the end pose. WHY: popping, lag and shimmer show only across frames,
// and the bookmark sweep freezes the sim. One PNG per readback: a request is in flight for a few frames, so
// consecutive PNGs are a few render frames apart (the sidecar records each one's frame number and rendered pose).
// ---------------------------------------------------------------------------
namespace {
struct SeqCfg {
    bool parsed = false, enabled = false;
    long startFrame = 300;
    int n = 0;                 // captures after the first
    float a[5] = {0, 0, 0, 0, 0}, b[5] = {0, 0, 0, 0, 0};
    int taken = 0;
    int every = 0;             // >0: LIVE mode (MC2_CAMERA_PARK="live@F+N/K"): a still every K frames, the camera is left to the mission script (intro pan)
    long span = 0;             // >0: CONTINUOUS pan ("...+N~S"): the pose moves every render frame over S frames; captures ride along as readback allows
};
SeqCfg g_seq;

void parse_seq_cfg() {
    if (g_seq.parsed) return;
    g_seq.parsed = true;
    const std::string text = mc2::gate::str<"MC2_CAMERA_PARK">();
    long liveF = 0; int liveN = 0, liveK = 0;
    if (sscanf(text.c_str(), "live@%ld+%d/%d", &liveF, &liveN, &liveK) == 3 && liveN > 0 && liveK > 0) {
        parse_capture_cfg();
        if (!g_cap.dir) return;
        g_seq.startFrame = liveF; g_seq.n = liveN - 1; g_seq.every = liveK; g_seq.enabled = true;
        return;
    }
    const size_t gt = text.find('>');
    if (gt == std::string::npos) return;
    parse_capture_cfg();
    if (!g_cap.dir) return;
    const size_t at = text.find('@');
    const bool atFirst = at != std::string::npos && at < gt;
    if (atFirst) g_seq.startFrame = atol(text.c_str() + at + 1);
    const size_t plus = text.find('+', gt);
    if (plus == std::string::npos) return;
    g_seq.n = atoi(text.c_str() + plus + 1);
    if (const size_t tilde = text.find('~', plus); tilde != std::string::npos) g_seq.span = atol(text.c_str() + tilde + 1);
    const std::string head = text.substr(0, atFirst ? at : gt);
    const std::string tail = text.substr(gt + 1, plus - gt - 1);
    if (g_seq.n < 1 || sscanf(head.c_str(), "%f,%f,%f,%f,%f", &g_seq.a[0], &g_seq.a[1], &g_seq.a[2], &g_seq.a[3], &g_seq.a[4]) != 5) return;
    if (sscanf(tail.c_str(), "%f,%f,%f,%f,%f", &g_seq.b[0], &g_seq.b[1], &g_seq.b[2], &g_seq.b[3], &g_seq.b[4]) != 5) return;
    g_seq.enabled = true;
    if (mc2_diag::tagRequested("VISUAL_CAPTURE")) mc2::fmt::print_err("[VISUAL_CAPTURE v1] sequence armed start_frame={:d} captures={:d} dir={}\n", mc2::fmt::as_i32(g_seq.startFrame), mc2::fmt::as_i32(g_seq.n + 1), mc2::fmt::safe(g_cap.dir));
}

bool seq_active() {
    parse_seq_cfg();
    parse_replay_cfg();
    return g_seq.enabled && g_seq.taken <= g_seq.n && g_replay.path == nullptr;
}

void seq_set_pose_t(float t) {
    if (!eye || gos::visual_capture::gameOwnsCamera) return;
    if (g_seq.a[4] <= 0.0f) return;   // altitude 0 = record the frames and leave the camera to the game (pilot hand-back checks)
    float v[5];
    for (int i = 0; i < 5; ++i) v[i] = g_seq.a[i] + (g_seq.b[i] - g_seq.a[i]) * t;
    glm::vec3 p; p.x = v[0]; p.y = v[1]; p.z = 0.0f;
    eye->setPosition(p, false);
    glm::vec3 rot; rot.x = v[3]; rot.y = v[2]; rot.z = v[4];
    eye->setRotation(rot);
}
void seq_set_pose(int k) { seq_set_pose_t(g_seq.n > 0 ? static_cast<float>(k) / static_cast<float>(g_seq.n) : 0.0f); }

}  // namespace

namespace gos { namespace visual_capture {

bool gameOwnsCamera = false;

bool active() {
    // Parse env once (cached). Unset path is a single int + 2 pointer checks,
    // no allocation.
    parse_capture_cfg();
    parse_replay_cfg();
    // The free-capture path is fully suppressed whenever a bookmark file is
    // configured (g_replay.path != nullptr) -- not just while the sweep runs.
    // A bookmark run must emit ONLY the deterministic bookmark PNGs (zero
    // frame*.png), even after the sweep finishes.
    const bool bookmarkConfigured = (g_replay.path != nullptr);
    const bool capActive = (!bookmarkConfigured && g_cap.frame >= 0 &&
                            g_cap.dir && !g_cap.done);
    const bool replayActive = (g_replay.path != nullptr && !g_replay.finished);
    return capActive || replayActive || seq_active();
}

}}  // namespace gos::visual_capture (reopened below)

// VK-MECH-CAPTURE-DETERMINISM-1: capture-mode-only gait-freeze predicate.
// The bookmark sweep freezes the SIM (bPaused via mc2VisualCaptureSetPaused) so
// scenarioTime + all unit updates stop -> byte-deterministic capture. But the
// RENDER path still calls Mech3DAppearance::update(animate=true) once per render
// frame (BattleMech::render, mech.cpp), which advances the stock gait by
// mechFrameRate * frameLength (a WALL-CLOCK global, NOT scenarioTime). So a mech's
// animation pose kept drifting run-to-run during the frozen sweep -> the center
// "mech island" jitter that forced OBJ_BOX masking in the near-oracle.
//
// This shim returns 1 iff a capture is ACTIVE *and* the sim is currently frozen
// for the sweep (bPaused bit of the packed pause state). mech3d.cpp gates the
// gait advance on !this, so:
//   * capture unset            -> shim is 0 -> ZERO behavior change (byte-safe);
//   * capture active, pre-sweep-> bPaused=0 -> gait runs, mechs reach their pose;
//   * capture active, in sweep -> bPaused=1 -> gait frozen -> deterministic.
// Purely capture-mode-only: live game (no capture env) never sees this.
extern "C" int mc2CaptureGaitFreezeActive() {
    if (!gos::visual_capture::active()) return 0;
    extern int mc2VisualCaptureGetPauseState();   // missiongui.cpp shim
    const int packed = mc2VisualCaptureGetPauseState();
    if (packed < 0) return 0;                      // no mission interface yet
    return (packed & 0x2) ? 1 : 0;                 // bPaused bit
}

namespace gos { namespace visual_capture {

void onPostRenderFrame(unsigned int frame, int sceneW, int sceneH) {
    // FIX #1: when a bookmark file is configured the free-capture path is
    // ALWAYS inert -- before, during, AND after the sweep. The deterministic
    // bookmark sweep owns the camera + sim freeze and reuses
    // MC2_VISUAL_CAPTURE_FRAME as its trigger frame; firing the live-camera
    // free capture (e.g. once g_replay.finished flips true) would write a
    // spurious nondeterministic frame*.png. A bookmark run therefore produces
    // ONLY the deterministic bookmark PNGs.
    const bool bookmarkConfigured = (g_replay.path != nullptr);
    const bool capActive = (!bookmarkConfigured && g_cap.frame >= 0 &&
                            g_cap.dir && !g_cap.done);
    const bool replayActive = (g_replay.path != nullptr && !g_replay.finished);
    const bool seqActive = seq_active();
    if (!capActive && !replayActive && !seqActive) return;       // zero-cost unset path

    // Only ride the smoke harness (no new driver). Outside smoke mode, do
    // nothing (mission name / seed determinism is only defined there).
    if (!SmokeMode::state().enabled) return;
    if (sceneW <= 0 || sceneH <= 0) return;

    const std::string mission = SmokeMode::state().mission.empty()
        ? std::string("unknown") : SmokeMode::state().mission;

    // Record the rendered pose before advancing a pan or reapplying a bookmark.
    if (eye) {
        g_renderedPos = eye->getPosition();
        const glm::vec3 rr = eye->getRotation();
        g_renderedProj = rr.x;
        g_renderedRot  = rr.y;
        g_renderedAlt  = eye->cameraAltitude;
    }

    // ---- (0) frame sequence: live sim, scripted camera pan (see SeqCfg) -----
    if (seqActive) {
        // Continuous pan: the camera moves every render frame as in play (step-and-hold leaves zero camera motion at most captures).
        if (g_seq.span > 0 && static_cast<long>(frame) >= g_seq.startFrame)
            seq_set_pose_t(std::min(1.0f, static_cast<float>(static_cast<long>(frame) - g_seq.startFrame) / static_cast<float>(g_seq.span)));
        if (g_vkReq.pending) {
            if (++g_vkReq.heldFrames >= kMaxCaptureHold) {
                if (mc2_diag::tagRequested("VISUAL_CAPTURE")) mc2::fmt::print_err("[VISUAL_CAPTURE v1] WARN no present readback for {} after {:d} frames -- capture dropped\n", g_vkReq.png.c_str(), mc2::fmt::as_u32(kMaxCaptureHold));
                g_vkReq.pending = false;
            }
        } else if (g_seq.every > 0) {
            if (static_cast<long>(frame) >= g_seq.startFrame && (static_cast<long>(frame) - g_seq.startFrame) % g_seq.every == 0) {
                char base[64];
                mc2::fmt::to_buf(base, "seq_{:04d}", mc2::fmt::as_u32(static_cast<unsigned>(g_seq.taken)));
                capture_to(g_cap.dir, base, mission, "seq", frame, sceneW, sceneH, static_cast<int>(g_seq.startFrame), /*deterministic=*/false);
                ++g_seq.taken;
            }
        } else if (static_cast<long>(frame) >= g_seq.startFrame + 2) {   // the park tick sets the first pose at startFrame; its image is the one after
            char base[64];
            mc2::fmt::to_buf(base, "seq_{:04d}", mc2::fmt::as_u32(static_cast<unsigned>(g_seq.taken)));
            capture_to(g_cap.dir, base, mission, "seq", frame, sceneW, sceneH, static_cast<int>(g_seq.startFrame), /*deterministic=*/false);
            ++g_seq.taken;
            if (g_seq.taken <= g_seq.n && g_seq.span <= 0) seq_set_pose(g_seq.taken);
        }
        return;
    }

    // ---- (1) single-frame free-capture primitive (EYEBALL MODE) -----------
    // capActive is already false whenever a bookmark file is configured (see
    // the guard above), so this path runs ONLY when no bookmark sweep exists.
    // It is the nondeterministic eyeball spot-check mode.
    // VK-FIELD-VFX-8: MC2_VISUAL_CAPTURE_ON_FIRE — GL twin of the present-PPM
    // fire-event pin. When set (with MC2_FX_FORCE_SPAWN), the trigger frame is
    // the fixture-armed g_mc2FxFireCaptureFrame (~0.5s after the first volley)
    // instead of the static MC2_VISUAL_CAPTURE_FRAME, so GL-vs-VK weapon-class
    // pairs capture the SAME fire-relative instant on both backends (a static
    // frame pin is volley roulette). Unarmed (0) = wait.
    long trigger = g_cap.frame;
    {
        static const bool s_onFire = mc2::gate::get<"MC2_VISUAL_CAPTURE_ON_FIRE">();
        if (s_onFire) {
            trigger = (::g_mc2FxFireCaptureFrame == 0)
                ? 0x7fffffffL : (long)::g_mc2FxFireCaptureFrame;
        }
    }
    if (capActive && static_cast<long>(frame) >= trigger) {
        char base[256];
        mc2::fmt::to_buf(base, "{}_frame{:d}", mission.c_str(), mc2::fmt::as_u32(frame));
        capture_to(g_cap.dir, base, mission, "frame", frame, sceneW, sceneH,
                   g_cap.frame, /*deterministic=*/false);
        g_cap.done = true;
    }

    // ---- (2) bookmark replay sweep (DETERMINISTIC, sim-frozen) -------------
    if (replayActive) {
        if (!g_replay.loaded) {
            g_replay.loaded = true;
            std::string fileMission;
            if (!load_bookmarks(g_replay.path, fileMission, g_replay.marks)) {
                mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] bookmark load FAILED path={}\n", mc2::fmt::safe(g_replay.path));
                g_replay.finished = true;
                return;
            }
            g_replay.mission = fileMission.empty() ? mission : fileMission;
            mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] loaded {:d} bookmarks (mission={})\n", mc2::fmt::as_size(g_replay.marks.size()), g_replay.mission.c_str());
        }

        // Wait for the deterministic trigger frame. Determinism does NOT come
        // from wall-clock alignment (that was the false premise of the old
        // wall-clock sim and is now moot): it comes from S9D's fixed-timestep
        // clock (scenarioTime = frame/30 under MC2_SMOKE_FIXED_TIMESTEP=1) plus
        // S9E's pinned render-shader clocks. At any given trigger frame both
        // runs therefore share the identical scenarioTime; we then freeze it
        // (and all shader clocks) for the whole sweep, so every animated source
        // is held at the same frozen phase across bookmarks AND across runs.
        if (!g_replay.triggered) {
            // CAPTURE-DETERMINISM-2: under the fixed clock the trigger is a SIM tick count, not the render frame
            // counter. Render frames also tick through the mission load (its length varies with async streaming:
            // 27 s vs 51 s loads), so "render frame 431" was sim tick 105..247 run to run and every animated
            // source (water, units, mech gestures) sat at a different phase. Sim tick N is the same state every run.
            // A bookmark file key "triggerSimFrame" (g_triggerSimFrame > 0) pins the sweep to that sim tick explicitly.
            const bool simPin = g_triggerSimFrame > 0;
            const long trigTarget = simPin ? g_triggerSimFrame : g_replay.triggerFrame;
            const long trigNow = (simPin || SmokeMode::fixedTimestepEnabled())
                ? static_cast<long>(SmokeMode::fixedClockSeconds() * 30.0 + 0.5)
                : static_cast<long>(frame);
            constexpr long kSimStallFrames = 3000;   // a mission whose sim never ticks must still capture, loudly
            const bool simStalled = static_cast<long>(frame) >= trigTarget + kSimStallFrames;
            if (trigNow < trigTarget && !simStalled) return;
            if (simStalled && trigNow < trigTarget) {
                g_replay.simStalled = true;
                mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] WARN sim stalled at tick {:d} (< trigger {:d}) after {:d} render frames; capturing anyway, NOT deterministic\n", mc2::fmt::as_i32(trigNow), mc2::fmt::as_i32(trigTarget), mc2::fmt::as_i32(static_cast<long>(frame)));
            }
            g_replay.triggered = true;
            // CAPTURE-FREEZE-AT-TRIGGER: hold movers, mech gait and tree sway (which advance per RENDER frame even while paused) from
            // this tick on, so every settle frame and both runs of an A/A see the same pose. Engaged here, at the trigger, never before.
            if (!mc2FreezeMoversActive()) {
                mc2FreezeMoversSet(1, -1);
                g_replay.freezeBySweep = true;
            }
            // Save + freeze the sim BEFORE the first settle window. From here on
            // scenarioTime and all unit/sensor/collision updates are frozen, so
            // every animated source (water UV, gosFX, light flicker, motion) is
            // constant across the sweep AND identical between two runs.
            int ps = mc2VisualCaptureGetPauseState();
            if (ps >= 0) {
                g_replay.pauseStateSaved = true;
                g_replay.savePauseState = ps;
                mc2VisualCaptureSetPaused(1);
            }
            // Save the full pre-sweep camera pose, including altitude (which
            // getRotation() does NOT report -- it leaves z=0).
            if (eye) {
                g_replay.saved = true;
                g_replay.savePos = eye->getPosition();
                g_replay.saveRot = eye->getRotation();
                g_replay.saveAlt = eye->cameraAltitude;   // public member
                mc2::fmt::print_err("[ADJUDICATION_POSE v1] pos={:.3f},{:.3f},{:.3f} rot(proj={:.3f},rot={:.3f}) alt={:.3f}\n",
                        g_replay.savePos.x, g_replay.savePos.y, g_replay.savePos.z,
                        g_replay.saveRot.x, g_replay.saveRot.y, g_replay.saveAlt);
            }
            mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] sweep triggered frame={:d} (triggerFrame={:d}) sim frozen, pauseState={:d}\n", mc2::fmt::as_u32(frame), mc2::fmt::as_i32(g_replay.triggerFrame), mc2::fmt::as_i32(g_replay.savePauseState));
        }

        if (g_vkReq.pending) {
            if (++g_vkReq.heldFrames < kMaxCaptureHold) return;
            mc2::fmt::print_err("[VISUAL_CAPTURE v1] WARN no present readback for {} after {:d} frames -- capture dropped\n", g_vkReq.png.c_str(), mc2::fmt::as_u32(kMaxCaptureHold));
            g_vkReq.pending = false;
        }
        if (g_replay.idx >= g_replay.marks.size()) {
            // Sweep done: restore camera (pos+rot+altitude) then the exact
            // pre-sweep pause flags, so a continuing sim resumes unchanged.
            restore_camera_pose();
            if (g_replay.pauseStateSaved)
                mc2VisualCaptureRestorePauseState(g_replay.savePauseState);
            if (g_replay.freezeBySweep) {
                mc2FreezeMoversSet(0, 0);   // thaw only the freeze this sweep engaged
                g_replay.freezeBySweep = false;
            }
            g_replay.finished = true;
            mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] sweep complete, camera + pause-state restored\n");
            // VK-NOINTEROP-STRICT-REVIEW: opt-in clean shutdown after the sweep so the
            // VK island destroy lines (forbidden_* counters) + the final [VK_PRESENT]
            // logHealth are emitted to the capture log. Without this the harness kills
            // the still-running game on timeout and those shutdown-only lines never
            // appear -- the exact reason the prior no-interop proof log lacked island
            // counters. Sets the same quitGame flag a window-close would; the mission
            // main loop polls it and calls gos_TerminateApplication() -> ordered VK
            // teardown (gameosmain.cpp mc2_vk_*_island_destroy). Off by default.
            if (mc2::gate::get<"MC2_VISUAL_CAPTURE_EXIT_AFTER">()) {
                ::quitGame = true;
                mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] MC2_VISUAL_CAPTURE_EXIT_AFTER=1 -> requesting clean shutdown (quitGame=true)\n");
            }
            return;
        }
        if (!g_replay.teleported) {
            apply_bookmark(g_replay.marks[g_replay.idx]);
            mc2vk::gpuprof::poseBegin();   // per-pose GPU pass / triangle window
            g_replay.teleported = true;
            g_replay.settleCount = 0;
            g_replay.extendCount = 0;
            if (g_replay.liveSec > 0.0 && g_replay.pauseStateSaved) {
                g_replay.liveRunning = true;
                g_replay.liveStart = static_cast<double>(scenarioTime);
                g_replay.liveFrames = 0;
                mc2VisualCaptureSetPaused(0);   // sim runs at the bookmark pose
                if (g_replay.freezeBySweep) mc2FreezeMoversSet(0, 0);   // live settle wants the sim and movers running
                mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] live settle start bookmark '{}' sec={:.3f} simStart={:.3f}\n", g_replay.marks[g_replay.idx].name.c_str(), g_replay.liveSec, g_replay.liveStart);
            }
            return;   // let the scene render at the new pose before capturing
        }
        if (g_replay.liveRunning) {
            apply_bookmark(g_replay.marks[g_replay.idx]);   // hold the pose while the sim runs
            ++g_replay.liveFrames;
            if (mc2::visual_capture::liveSettleStep(static_cast<double>(scenarioTime), g_replay.liveStart, g_replay.liveSec,
                    g_replay.liveFrames, mc2::visual_capture::liveSettleMaxFrames(g_replay.liveSec)) == mc2::visual_capture::LiveSettleStep::Run)
                return;
            mc2VisualCaptureSetPaused(1);
            if (g_replay.freezeBySweep) mc2FreezeMoversSet(1, -1);
            g_replay.liveRunning = false;
            g_replay.settleCount = 0;
            mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] live settle done bookmark '{}' frames={:d} simElapsed={:.3f}\n", g_replay.marks[g_replay.idx].name.c_str(), mc2::fmt::as_i32(g_replay.liveFrames), static_cast<double>(scenarioTime) - g_replay.liveStart);
            return;
        }
        // VK-FIRST-BOOKMARK-POSE-1: verify the pose THIS just-rendered frame used
        // (eye still reflects update()+render output; we have NOT re-applied yet
        // this frame) matches the bookmark. With freezeScriptedCameraForCapture()
        // this holds from the first settle frame; the check is a bounded guard
        // against any residual/future scripted writer that still yanks the camera.
        const int kMaxPoseExtend = 30;
        const bool renderedOk = rendered_pose_matches(g_replay.marks[g_replay.idx]);
        // Re-apply each settle frame (and re-freeze scripted overrides) so any
        // residual swoop/goal logic cannot drift the pose. Sim is frozen, so
        // settle only flushes render-side streaming / chunk-LOD admission /
        // shadow warmup / bloom history.
        apply_bookmark(g_replay.marks[g_replay.idx]);
        if (g_replay.settleCount < g_replay.settleFrames) {
            ++g_replay.settleCount;
            return;
        }
        // Frame-count settle elapsed. Additionally require the rendered pose to
        // match the bookmark; if a scripted writer still drifted it, extend
        // (bounded) so the re-applied+frozen pose gets a fresh render first.
        if (!renderedOk && g_replay.extendCount < kMaxPoseExtend) {
            if (g_replay.extendCount == 0)
                mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] bookmark '{}' rendered pose off-bookmark; extending settle (pose-verify guard)\n", g_replay.marks[g_replay.idx].name.c_str());
            ++g_replay.extendCount;
            return;
        }
        if (!renderedOk)
            mc2::fmt::print_err("[VISUAL_CAPTURE v1.5] WARN bookmark '{}' still off-pose after {:d} extend frames -- capturing anyway\n", g_replay.marks[g_replay.idx].name.c_str(), mc2::fmt::as_i32(kMaxPoseExtend));
        // Settled: capture this bookmark. The capture is byte-stable ONLY when
        // the deterministic clock (S9D sim + S9E shader, MC2_SMOKE_FIXED_TIMESTEP)
        // is engaged; without it the sweep freeze holds scenarioTime constant
        // within one run but two runs reach the trigger frame at different clock
        // values. Stamp the sidecar honestly so a Baseline-A golden is never
        // mislabeled deterministic when it is not.
        // CAPTURE-FREEZE-AT-TRIGGER: a stalled sim captured at whatever tick it stopped on, which differs run to run.
        const bool deterministic = SmokeMode::fixedTimestepEnabled() && !g_replay.simStalled;
        const Bookmark& bm = g_replay.marks[g_replay.idx];
        // Flatten the bookmark name into a filename token so a name cannot
        // escape the capture dir (path traversal / separators).
        std::string safeName = bm.name;
        for (char& c : safeName) {
            if (c == '/' || c == '\\' || c == ':' || c == '.')
                c = '_';
        }
        char base[256];
        mc2::fmt::to_buf(base, "{}_{}", g_replay.mission.c_str(), safeName.c_str());
        mc2vk::gpuprof::poseEnd(safeName);
        capture_to(g_replay.dir, base, g_replay.mission, bm.name,
                   frame, sceneW, sceneH,
                   g_replay.triggerFrame, deterministic);
        ++g_replay.idx;
        g_replay.teleported = false;
    }
}

// CAMERA-PARK-1 (ported from vk branch 4b69ef78): see header. Camera
// pose pin from @frame (default 300); sim keeps running.
void cameraParkTick(unsigned int frame, bool afterRender)
{
    static const std::string s_parkText = mc2::gate::str<"MC2_CAMERA_PARK">();   // "" when unset or empty
    static const char* s_park = mc2::gate::isSet<"MC2_CAMERA_PARK">() ? s_parkText.c_str() : nullptr;
    static const bool s_movingSequence = [] {
        if (s_parkText.find('>') == std::string::npos) return false;
        parse_seq_cfg();
        return !g_seq.enabled || !std::equal(g_seq.a, g_seq.a + 5, g_seq.b);
    }();
    if (!s_park || !eye || s_movingSequence != afterRender)
        return;
    static bool s_parked = false;
    static long s_parkFrame = 300;
    static float pv[5] = {0, 0, 0, 0, 0};
    static bool s_parsed = false;
    if (!s_parsed) {
        s_parsed = true;
        char buf[160];
        strncpy(buf, s_park, sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = 0;
        if (char* at = strchr(buf, '@')) { s_parkFrame = atol(at + 1); *at = 0; }
        int n = sscanf(buf, "%f,%f,%f,%f,%f", &pv[0], &pv[1], &pv[2], &pv[3], &pv[4]);
        if (n < 5 || pv[4] <= 0.0f) s_park = nullptr;  // malformed, or altitude 0 (leave the camera to the game) -> off
    }
    if (s_park && (!s_movingSequence || !s_parked) && static_cast<long>(frame) >= s_parkFrame) {
        glm::vec3 p; p.x = pv[0]; p.y = pv[1]; p.z = 0.0f;
        eye->setPosition(p, false);
        glm::vec3 rot; rot.x = pv[3]; rot.y = pv[2]; rot.z = pv[4];
        eye->setRotation(rot);
        eye->freezeScriptedCameraForCapture();
        if (!s_parked) {
            s_parked = true;
            mc2::fmt::print_err("[CAMERA_PARK v1] frame={:d} pos={:.0f},{:.0f} rot={:.0f} proj={:.0f} alt={:.0f}\n", mc2::fmt::as_u32(frame), pv[0], pv[1], pv[2], pv[3], pv[4]);
        }
    }
}

}}  // namespace gos::visual_capture

namespace gos { namespace visual_capture {

bool cleanFrame() {
    static const bool s_clean = mc2::gate::get<"MC2_VISUAL_CAPTURE_CLEAN">();
    return s_clean;
}

bool vkCapturePending() { return g_vkReq.pending; }
unsigned long long vkCapturePendingSince() { return g_vkReq.frame; }

bool writePngBottomUpRgba(mc2::czstring path, unsigned int w, unsigned int h, const unsigned char* rgba, bool exclusive) {
    // sharedImg rows are bottom-up (GL orientation); PNG wants top-down.
    std::vector<unsigned char> rgb(static_cast<size_t>(w) * h * 3);
    for (unsigned y = 0; y < h; ++y) {
        const unsigned char* src = rgba + static_cast<size_t>((h - 1 - y)) * w * 4;
        unsigned char* dst = rgb.data() + static_cast<size_t>(y) * w * 3;
        for (unsigned x = 0; x < w; ++x) {
            dst[x * 3 + 0] = src[x * 4 + 0];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 2];
        }
    }
    return write_png_rgb(path, static_cast<int>(w), static_cast<int>(h), rgb, exclusive);
}

void vkCaptureDeliver(unsigned int w, unsigned int h, const unsigned char* rgba) {
    if (!g_vkReq.pending) return;
    g_vkReq.pending = false;
    if (!rgba || w == 0 || h == 0) return;
    if (static_cast<int>(w) != g_vkReq.w || static_cast<int>(h) != g_vkReq.h)
        mc2::fmt::print_err("[VISUAL_CAPTURE v1] WARN VK present {:d}x{:d} != requested {:d}x{:d} (PNG uses present size)\n", mc2::fmt::as_u32(w), mc2::fmt::as_u32(h), mc2::fmt::as_i32(g_vkReq.w), mc2::fmt::as_i32(g_vkReq.h));
    if (writePngBottomUpRgba(g_vkReq.png.c_str(), w, h, rgba)) {
        mc2::fmt::print_err("[VISUAL_CAPTURE v1] wrote {} ({:d}x{:d}) src=vk_present\n", g_vkReq.png.c_str(), mc2::fmt::as_u32(w), mc2::fmt::as_u32(h));
        fflush(stderr);
    }
}

}}  // namespace gos::visual_capture
