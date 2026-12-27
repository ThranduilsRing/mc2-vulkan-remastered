// Zero-extent / out-of-date decisions: a minimized window skips the frame and keeps the swapchain, everything else rebuilds.
#include "doctest.h"
#include "present_surface_policy.h"
#include "fullscreen_model.h"

using namespace mc2::present;

TEST_CASE("zero surface extent skips the frame")
{
	CHECK(decideSurfaceAction(false, true, 0, 0) == SurfaceAction::SkipFrame);
	CHECK(decideSurfaceAction(false, true, 0, 480) == SurfaceAction::SkipFrame);
	CHECK(decideSurfaceAction(false, true, 854, 0) == SurfaceAction::SkipFrame);
}

TEST_CASE("a real extent, an undefined extent, a failed query or an offscreen window proceed")
{
	CHECK(decideSurfaceAction(false, true, 854, 480) == SurfaceAction::Proceed);
	CHECK(decideSurfaceAction(false, true, kSurfaceExtentUndefined, kSurfaceExtentUndefined) == SurfaceAction::Proceed);
	CHECK(decideSurfaceAction(false, false, 0, 0) == SurfaceAction::Proceed);
	CHECK(decideSurfaceAction(true, true, 0, 0) == SurfaceAction::Proceed);
}

TEST_CASE("resize decision: apply, none, and a failed size is held until the drawable changes")
{
	CHECK(decideResize(1920, 1080, 2560, 1440, 0, 0) == ResizeAction::Apply);
	CHECK(decideResize(1920, 1080, 1920, 1080, 0, 0) == ResizeAction::None);
	CHECK(decideResize(1920, 1080, 2560, 1440, 2560, 1440) == ResizeAction::HoldFailed);   // refused size: no per-frame retry
	CHECK(decideResize(1920, 1080, 3840, 2160, 2560, 1440) == ResizeAction::Apply);        // a different request retries
	CHECK(decideResize(1920, 1080, 1920, 1080, 1920, 1080) == ResizeAction::None);         // back at the working size wins
}

TEST_CASE("clamp policy split: options apply resizes the physical window, boot/legacy requests keep it")
{
	const ScreenModePlan boot = planScreenMode(true, false, 2560, 1440, 800, 600);
	CHECK(boot.logicalW == 800); CHECK(boot.logicalH == 600); CHECK(boot.physW == 0); CHECK(boot.physH == 0);
	const ScreenModePlan opt = planScreenMode(true, true, 2560, 1440, 800, 600);
	CHECK(opt.logicalW == 800); CHECK(opt.logicalH == 600); CHECK(opt.physW == 2560); CHECK(opt.physH == 1440);
	const ScreenModePlan editor = planScreenMode(false, false, 1280, 720, 800, 600);
	CHECK(editor.logicalW == 1280); CHECK(editor.physW == 1280); CHECK(editor.physH == 720);
	CHECK(opt.fullscreenMode); CHECK_FALSE(boot.fullscreenMode); CHECK_FALSE(editor.fullscreenMode);
}

TEST_CASE("fullscreen branch: an options apply changes the display mode live, other callers keep the desktop")
{
	CHECK(planPhysicalResize(false, true, 2560, 1440, 3840, 2160, true) == PhysResizeAction::SetWindowSize);
	CHECK(planPhysicalResize(false, false, 1280, 720, 3840, 2160, false) == PhysResizeAction::SetWindowSize);
	CHECK(planPhysicalResize(true, true, 2560, 1440, 3840, 2160, true) == PhysResizeAction::DisplayMode);
	CHECK(planPhysicalResize(true, true, 3840, 2160, 3840, 2160, true) == PhysResizeAction::DesktopMode);   // back to borderless desktop
	CHECK(planPhysicalResize(true, true, 1234, 567, 3840, 2160, false) == PhysResizeAction::Keep);         // the display does not offer it
	CHECK(planPhysicalResize(true, false, 2560, 1440, 3840, 2160, true) == PhysResizeAction::Keep);        // editor canvas: never a mode switch
}

TEST_CASE("a failed resize hold does not survive a later successful resize (A fails, B applies, A requested again)")
{
	ResizeHold hold;
	uint32_t curW = 1920, curH = 1080;
	// frame 1: size A fails and rolls back
	hold.onFrame(curW, curH, 2560, 1440);
	CHECK(decideResize(curW, curH, 2560, 1440, hold.w, hold.h) == ResizeAction::Apply);
	hold.onFailed(2560, 1440);
	// frame 2: size B applies
	hold.onFrame(curW, curH, 3840, 2160);
	CHECK(decideResize(curW, curH, 3840, 2160, hold.w, hold.h) == ResizeAction::Apply);
	curW = 3840; curH = 2160; hold.onApplied();
	// frame 3: A is requested again; the earlier (possibly transient) failure must not hold it
	hold.onFrame(curW, curH, 2560, 1440);
	CHECK(decideResize(curW, curH, 2560, 1440, hold.w, hold.h) == ResizeAction::Apply);
}

TEST_CASE("a failed resize is still held until the drawable changes when nothing else applied")
{
	ResizeHold hold;
	hold.onFailed(2560, 1440);
	hold.onFrame(1920, 1080, 2560, 1440);
	CHECK(decideResize(1920, 1080, 2560, 1440, hold.w, hold.h) == ResizeAction::HoldFailed);
}

TEST_CASE("every swapchain rebuild under HDR (or a shared image of another format) re-runs the present-stack build")
{
	CHECK(swapchainRebuildNeedsPresentStack(true, false));    // VSync change while HDR: encode framebuffers were dropped with the chain
	CHECK(swapchainRebuildNeedsPresentStack(false, true));
	CHECK(swapchainRebuildNeedsPresentStack(true, true));
	CHECK_FALSE(swapchainRebuildNeedsPresentStack(false, false));   // plain SDR: nothing to rebuild
}

// FULLSCREEN-RES: the production transitions (fullscreen_transition.h, the same templates gos_render.cpp instantiates over SDL) over a model of SDL
// (fullscreen_model.h). The preferences side of these paths (options.cfg save and reload) is in test_preferences.cpp.
namespace {
using mc2::present::model::FakeSdl;

FsResult bootWindow(FakeSdl& sdl, unsigned savedW, unsigned savedH, StartupFailure* startup = nullptr, bool createdFullscreen = true) {
	sdl.full = createdFullscreen; sdl.shown = false; sdl.createW = savedW ? savedW : 800; sdl.createH = savedH ? savedH : 600;
	StartupFailure local;
	const FsApply created = applyAtCreation(sdl, createdFullscreen, savedW, savedH);
	sdl.show();
	return createdFullscreen ? verifyBootFullscreen(sdl, created, savedW, savedH, startup ? *startup : local) : FsResult{};
}
}

TEST_CASE("boot: a saved size in the mode list is the exclusive mode once the window is shown")
{
	FakeSdl sdl; const FsResult r = bootWindow(sdl, 1920, 1080);
	CHECK(r.ok); CHECK(r.fullscreen); CHECK(r.drawW == 1920u); CHECK(r.drawH == 1080u);
}

namespace {
int g_delivered = 0; unsigned g_deliveredDrawW = 0;
void countingHook(unsigned, unsigned, unsigned dw, unsigned) { ++g_delivered; g_deliveredDrawW = dw; }
}

TEST_CASE("the first show judges a fullscreen start, holds a refusal until a hook exists and delivers at once to one that does")
{
	{   // creation and show run before the hook: held, delivered by setHook
		FakeSdl sdl; sdl.full = true; sdl.shown = false; sdl.createW = 1600; sdl.createH = 900;
		const FsApply created = applyAtCreation(sdl, true, 1600, 900);
		FailureRelay relay; g_delivered = 0;
		const FsResult r = showBootWindow(sdl, true, created, 1600, 900, relay);
		CHECK_FALSE(r.ok); CHECK(relay.startup.pending); CHECK(g_delivered == 0);
		relay.setHook(&countingHook);
		CHECK(g_delivered == 1); CHECK(g_deliveredDrawW == 3840u); CHECK_FALSE(relay.startup.pending);
	}
	{   // the hook exists already
		FakeSdl sdl; sdl.full = true; sdl.shown = false; sdl.createW = 1600; sdl.createH = 900;
		const FsApply created = applyAtCreation(sdl, true, 1600, 900);
		FailureRelay relay; relay.setHook(&countingHook); g_delivered = 0;
		showBootWindow(sdl, true, created, 1600, 900, relay);
		CHECK(g_delivered == 1);
	}
	{   // a windowed start judges nothing
		FakeSdl sdl; sdl.full = false; sdl.shown = false;
		FailureRelay relay; relay.setHook(&countingHook); g_delivered = 0;
		const FsResult r = showBootWindow(sdl, false, FsApply{}, 1600, 900, relay);
		CHECK(r.ok); CHECK(sdl.shown); CHECK(g_delivered == 0);
	}
}

TEST_CASE("a high-density display: the desktop mode is judged in pixels, an exclusive mode by its own size")
{
	FakeSdl sdl; sdl.dW = 1920; sdl.dH = 1080; sdl.density = 2.0f;
	const FsResult r = enterFullscreen(sdl, 1280, 720);
	CHECK(r.ok); CHECK(r.fullscreen); CHECK(r.drawW == 1280u); CHECK(r.drawH == 720u);
	CHECK(sdl.hasMode);   // the exclusive mode was kept, not replaced by a desktop-size fallback
	FakeSdl desk; desk.dW = 1920; desk.dH = 1080; desk.density = 2.0f;
	const FsResult d = enterFullscreen(desk, 0, 0);
	CHECK(d.ok); CHECK(d.drawW == 3840u);
}

TEST_CASE("boot: a size not in the mode list is held with the real desktop size (the hidden window reported the refused size)")
{
	FakeSdl sdl; StartupFailure startup;
	const FsResult r = bootWindow(sdl, 1600, 900, &startup);
	CHECK_FALSE(r.ok); CHECK(r.fullscreen); CHECK(r.drawW == 3840u);
	REQUIRE(startup.pending);
	CHECK(startup.refusedW == 1600u); CHECK(startup.drawW == 3840u); CHECK(startup.drawH == 2160u);
}

TEST_CASE("boot: a listed size the driver refuses when the window is shown falls back to desktop fullscreen once and is held")
{
	FakeSdl sdl; sdl.refuseExclusiveOnShow = true; StartupFailure startup;
	const FsResult r = bootWindow(sdl, 1920, 1080, &startup);
	CHECK_FALSE(r.ok); CHECK(r.fullscreen); CHECK(r.drawW == 3840u); CHECK(r.drawH == 2160u);
	CHECK(startup.pending);
	CHECK_FALSE(sdl.hasMode);                // the refused mode is not left for the next entry to retry
}

TEST_CASE("an exclusive entry the driver refuses leaves desktop fullscreen, not a window, and reports once")
{
	FakeSdl sdl; sdl.refuseExclusiveOnShow = true;
	const FsResult r = enterFullscreen(sdl, 1920, 1080);
	CHECK_FALSE(r.ok); CHECK(r.fullscreen); CHECK(r.drawW == 3840u); CHECK(r.drawH == 2160u);
	const FsCompletion c = completeFullscreenRequest(true, r);
	CHECK(c.report); CHECK_FALSE(c.reconcileEnvironment); CHECK(c.drawW == 3840u);
}

TEST_CASE("a refused fullscreen entry reports no size and reconciles the flag: a window's client size is not a resolution")
{
	FakeSdl sdl; sdl.refuseFullscreen = true; sdl.winW = 1412; sdl.winH = 803;
	const FsResult r = enterFullscreen(sdl, 1920, 1080);
	CHECK_FALSE(r.ok); CHECK_FALSE(r.fullscreen);
	const FsCompletion c = completeFullscreenRequest(true, r);
	CHECK(c.report); CHECK(c.reconcileEnvironment); CHECK_FALSE(c.fullscreen);
	CHECK(c.drawW == 0u); CHECK(c.drawH == 0u);
	CHECK_FALSE(reconcileSavedSize(1920, 1080, 1920, 1080, c.drawW, c.drawH).changed);   // the saved size stays
}

TEST_CASE("an advertised mode the driver rejects on a fullscreen window: the previous mode AND fullscreen come back")
{
	FakeSdl sdl; bootWindow(sdl, 1920, 1080);
	sdl.rejectsWidth = 2560;
	const FsMode want{2560, 1440};
	const FsResult r = changeFullscreenMode(sdl, &want);
	CHECK_FALSE(r.ok); CHECK(r.fullscreen); CHECK(sdl.full); CHECK(r.drawW == 1920u); CHECK(r.drawH == 1080u);
}

TEST_CASE("fullscreen entry reads the mode list only when the saved size needs it")
{
	{ FakeSdl sdl; bootWindow(sdl, 1920, 1080, nullptr, false); CHECK(sdl.exactCalls == 0); CHECK(sdl.setModeCalls == 0); CHECK(sdl.setFullscreenCalls == 0); }   // windowed start
	{ FakeSdl sdl; bootWindow(sdl, 0, 0); CHECK(sdl.exactCalls == 0); }                // no saved size
	{ FakeSdl sdl; bootWindow(sdl, 3840, 2160); CHECK(sdl.exactCalls == 0); }          // the desktop size
	{ FakeSdl sdl; const FsResult r = bootWindow(sdl, 4096, 2160); CHECK(sdl.exactCalls == 0); CHECK(r.ok); CHECK(r.drawW == 3840u); }   // larger than the display: desktop, nothing reported
	{ FakeSdl sdl; bootWindow(sdl, 1920, 1080); CHECK(sdl.exactCalls == 1); }          // a start at another size pays once
}

TEST_CASE("desktop entry on a scaled display: the desktop mode is in points, the drawable in pixels")
{
	FakeSdl sdl; sdl.dW = 2560; sdl.dH = 1440; sdl.density = 1.5f;
	const FsResult r = enterFullscreen(sdl, 2560, 1440);
	CHECK(r.ok); CHECK(r.drawW == 3840u); CHECK(r.drawH == 2160u);
	CHECK_FALSE(completeFullscreenRequest(true, r).report);
}

TEST_CASE("a slow desktop that answers the first read with the old size is not judged failed")
{
	FakeSdl sdl; sdl.slowDesktop = true;
	const FsResult r = enterFullscreen(sdl, 1920, 1080);
	CHECK(r.ok); CHECK(r.drawW == 1920u);
}

TEST_CASE("a mode SDL refuses is restored and not kept")
{
	FakeSdl sdl; bootWindow(sdl, 1920, 1080);
	sdl.refuseSet = true;
	const FsMode want{2560, 1440};
	const FsResult r = changeFullscreenMode(sdl, &want);
	CHECK_FALSE(r.ok); CHECK(r.fullscreen); CHECK(r.drawW == 1920u);
}

TEST_CASE("the failure report never overwrites a later pick")
{
	CHECK_FALSE(reconcileSavedSize(1920, 1080, 2560, 1440, 3840, 2160).changed);
	CHECK_FALSE(reconcileSavedSize(2560, 1440, 2560, 1440, 0, 0).changed);
	CHECK(reconcileSavedSize(2560, 1440, 2560, 1440, 1920, 1080).changed);
}

TEST_CASE("fullscreen entry plan: desktop, exclusive, unsupported, larger than the display")
{
	CHECK(planFullscreenEntry(0, 0, 3840, 2160, false) == FullscreenEntry::Desktop);
	CHECK(planFullscreenEntry(3840, 2160, 3840, 2160, true) == FullscreenEntry::Desktop);
	CHECK(planFullscreenEntry(1920, 1080, 3840, 2160, true) == FullscreenEntry::Exclusive);
	CHECK(planFullscreenEntry(1920, 1080, 3840, 2160, false) == FullscreenEntry::Unsupported);
	CHECK(planFullscreenEntry(4096, 2160, 3840, 2160, true) == FullscreenEntry::Desktop);
	CHECK(planFullscreenEntry(3840, 2400, 3840, 2160, true) == FullscreenEntry::Desktop);
}

TEST_CASE("a logical or video canvas change never resizes the fullscreen surface")
{
	FakeSdl sdl; bootWindow(sdl, 1920, 1080);
	const int modeCalls = sdl.setModeCalls, fsCalls = sdl.setFullscreenCalls;
	// an 800x600 canvas request: the clamp pins the logical size and sends no physical size, so no mode change is planned at all
	const ScreenModePlan p = planScreenMode(true, false, 800, 600, 800, 600);
	CHECK(p.physW == 0); CHECK(p.physH == 0); CHECK_FALSE(p.fullscreenMode);
	CHECK(planPhysicalResize(true, p.fullscreenMode, 800, 600, 3840, 2160, true) == PhysResizeAction::Keep);
	CHECK(sdl.setModeCalls == modeCalls); CHECK(sdl.setFullscreenCalls == fsCalls);
	unsigned w, h; sdl.drawable(&w, &h);
	CHECK(w == 1920u); CHECK(h == 1080u); CHECK(sdl.full);
}

TEST_CASE("a kept mode is reused only on the display the window is on")
{
	CHECK(reuseKeptMode(1920, 1080, 1, 1920, 1080, 1));
	CHECK_FALSE(reuseKeptMode(1920, 1080, 1, 1920, 1080, 2));   // both monitors list 1920x1080: the old display's mode must not win
	CHECK_FALSE(reuseKeptMode(1920, 1080, 1, 2560, 1440, 1));
}

TEST_CASE("mode list count comes from the active display and never goes negative")
{
	CHECK(modeListCount(0) == 0);
	CHECK(modeListCount(-1) == 0);       // a failed enumeration
	CHECK(modeListCount(37) == 37);      // the active display, not display 0's count
}

namespace {
// Two monitors that offer different lists; display 1 has one mode whose read fails.
struct TwoDisplays {
	int countCalls[2] = {0, 0};
	int count(int d) { ++countCalls[d]; return d == 0 ? 2 : 4; }
	bool read(int d, int i, int* w, int* h, int* bpp) {
		if (d == 0) { *w = 800; *h = 600; *bpp = 32; return i < 2; }
		if (i == 2) return false;
		*w = 1000 + i; *h = 500; *bpp = 32; return true;
	}
};
}

TEST_CASE("the mode list of the active display is counted and read on that display, and a failed read is dropped")
{
	TwoDisplays d;
	const auto onSecond = listDisplayModes(d, 1);
	REQUIRE(onSecond.size() == 3);                       // 4 counted on display 1, one failed read dropped
	CHECK(onSecond[0].w == 1000); CHECK(onSecond[1].w == 1001); CHECK(onSecond[2].w == 1003);
	CHECK(d.countCalls[0] == 0);                         // display 0 was never asked
	const auto onFirst = listDisplayModes(d, 0);
	CHECK(onFirst.size() == 2);
	CHECK(onFirst[0].w == 800);
}

TEST_CASE("the editor is held to 60 FPS unless the player's own limit is lower")
{
	CHECK(editorFrameCap(0) == 60);       // the game's default Off is not a lower limit
	CHECK(editorFrameCap(120) == 60);
	CHECK(editorFrameCap(240) == 60);
	CHECK(editorFrameCap(60) == 60);
	CHECK(editorFrameCap(30) == 30);      // a lower player limit still wins
	CHECK(editorFrameCap(59) == 59);
	CHECK(editorFrameCap(-1) == 60);
}

TEST_CASE("the editor frame period is rounded up so 60 FPS never runs faster than the cap")
{
	CHECK(editorFramePeriodNs(60) == 16666667);
	CHECK(editorFramePeriodNs(60) * 60 >= 1000000000LL);
	CHECK(editorFramePeriodNs(30) == 33333334);
	CHECK(editorFramePeriodNs(0) == 0);
}

TEST_CASE("the ImGui upload buffer ring covers every frame in flight")
{
	CHECK(imguiUploadBufferSlots(0, 1) == 2);   // the backend needs at least two slots
	CHECK(imguiUploadBufferSlots(1, 3) == 3);   // an offscreen surface has one placeholder image but three frames in flight
	CHECK(imguiUploadBufferSlots(2, 3) == 3);   // a two-image chain must not wrap inside a three-frame window
	CHECK(imguiUploadBufferSlots(3, 3) == 3);
	CHECK(imguiUploadBufferSlots(4, 3) == 4);   // a wider chain keeps its own count
	CHECK(imguiUploadBufferSlots(1, 0) == 2);
}
