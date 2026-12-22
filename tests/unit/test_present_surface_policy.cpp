// Zero-extent / out-of-date decisions: a minimized window skips the frame and keeps the swapchain, everything else rebuilds.
#include "doctest.h"
#include "present_surface_policy.h"
#include "fullscreen_transition.h"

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

// FULLSCREEN-RES: the production transitions (fullscreen_transition.h, the same templates gos_render.cpp instantiates over SDL) driven over
// a model of SDL and of the options.cfg owner. The model only answers SDL's questions; the decisions are production code.
namespace {
struct FakeSdl {
	static constexpr unsigned dW = 3840, dH = 2160;
	bool full = false;
	unsigned winW = 1280, winH = 720;        // windowed client size
	bool hasMode = false; FsMode mode;       // the explicit exclusive mode SDL holds
	bool refuseSet = false;                  // SDL_SetWindowFullscreenMode returns false
	bool driverRejects = false;              // SDL 3.4: returns true, the update failed and the mode is not shown
	bool refuseFullscreen = false;           // SDL_SetWindowFullscreen fails
	bool has1440 = true;
	bool lastRejected = false;
	unsigned shownW = 0, shownH = 0;         // what the display really shows while fullscreen
	bool offers(unsigned w, unsigned h) const { return w == 1920 || w == 3840 || w == 1280 || (w == 2560 && h == 1440 && has1440); }
	void refresh() { shownW = hasMode && !lastRejected ? mode.w : dW; shownH = hasMode && !lastRejected ? mode.h : dH; }
	bool desktopSize(unsigned* w, unsigned* h) { *w = dW; *h = dH; return true; }
	bool exactMode(unsigned w, unsigned h) { return offers(w, h); }
	std::optional<FsMode> getMode() { if (!hasMode) return std::nullopt; return mode; }
	bool setMode(const FsMode* m) {
		if (refuseSet) return false;
		hasMode = m != nullptr; if (m) mode = *m;
		lastRejected = m && driverRejects;   // the failed update leaves the old display mode in place
		if (!lastRejected && full) refresh();
		return true;
	}
	bool setFullscreen(bool on) {
		if (on && refuseFullscreen) return false;
		if (on && !full) { full = true; refresh(); }
		else if (!on) full = false;
		return true;
	}
	bool isFullscreen() { return full; }
	void drawable(unsigned* w, unsigned* h) { *w = full ? shownW : winW; *h = full ? shownH : winH; }
	void sync() {}
};

// The options.cfg owner: prefs, the gos saved size, Environment.fullScreen, the persisted text, the creation-time hold.
struct Game {
	FakeSdl sdl;
	long prefW = 0, prefH = 0; bool prefFull = false;
	long cfgW = 0, cfgH = 0;                 // options.cfg as last saved
	unsigned savedW = 0, savedH = 0;
	bool envFull = false;
	StartupFailure startup;
	void save() { cfgW = prefW; cfgH = prefH; }
	void hook(unsigned rw, unsigned rh, unsigned dw, unsigned dh) {
		const SavedSize k = reconcileSavedSize(prefW, prefH, rw, rh, dw, dh);
		if (!k.changed) return;
		prefW = k.w; prefH = k.h; save(); savedW = unsigned(k.w); savedH = unsigned(k.h);
	}
	void setHook() { startup.deliver([this](unsigned a, unsigned b, unsigned c, unsigned d) { hook(a, b, c, d); }); }
	void complete(bool want, const FsResult& r) {
		const FsCompletion c = completeFullscreenRequest(want, r);
		if (c.reconcileEnvironment) envFull = c.fullscreen;
		if (c.report) hook(savedW, savedH, c.drawW, c.drawH);
	}
	bool enter() { const FsResult r = enterFullscreen(sdl, savedW, savedH); complete(true, r); return r.ok; }
	// create_window: created fullscreen when prefs say so; the saved size is the creation size
	void boot(bool createdFullscreen) {
		savedW = unsigned(prefW); savedH = unsigned(prefH); sdl.full = createdFullscreen;
		const FsApply a = applySavedFullscreenMode(sdl, savedW, savedH);
		if (createdFullscreen) sdl.refresh();
		if (!a.ok && createdFullscreen) { unsigned w, h; sdl.drawable(&w, &h); startup.hold(savedW, savedH, w, h); }
		envFull = prefFull;
	}
	void applyPrefsReplay() {                // set_window_fullscreen(prefs.fullScreen): entry only when the window is not fullscreen
		setHook(); savedW = unsigned(prefW); savedH = unsigned(prefH);
		if (prefFull && !sdl.full) enter();
	}
	// gos_ApplyOptionsResolution + the mode apply of resize_window
	bool optionsApply(unsigned w, unsigned h) {
		savedW = w; savedH = h; prefW = long(w); prefH = long(h); save();
		bool applied = true;
		switch (planPhysicalResize(sdl.full, true, w, h, FakeSdl::dW, FakeSdl::dH, sdl.offers(w, h))) {
			case PhysResizeAction::SetWindowSize: sdl.winW = w; sdl.winH = h; break;
			case PhysResizeAction::DesktopMode: { const FsResult r = changeFullscreenMode(sdl, nullptr); applied = r.ok; if (!r.ok) hook(w, h, r.drawW, r.drawH); break; }
			case PhysResizeAction::DisplayMode: { const FsMode m{w, h}; const FsResult r = changeFullscreenMode(sdl, &m); applied = r.ok; if (!r.ok) hook(w, h, r.drawW, r.drawH); break; }
			case PhysResizeAction::Keep: { applied = false; unsigned dw, dh; sdl.drawable(&dw, &dh); hook(w, h, dw, dh); break; }
		}
		return applied;
	}
	void toggle(bool want) {
		envFull = want; prefFull = want;
		if (want && !sdl.full) enter();
		else if (!want) sdl.full = false;
	}
	unsigned drawW() { unsigned w, h; sdl.drawable(&w, &h); return w; }
	unsigned drawH() { unsigned w, h; sdl.drawable(&w, &h); return h; }
};
}

TEST_CASE("BH-2a: a saved fullscreen resolution survives a restart (window created fullscreen)")
{
	Game g; g.prefW = 1920; g.prefH = 1080; g.prefFull = true;
	g.boot(true); g.applyPrefsReplay();      // the window already is fullscreen: the replay is not where the mode gets applied
	CHECK(g.drawW() == 1920u); CHECK(g.drawH() == 1080u); CHECK(g.sdl.full); CHECK(g.envFull);
}

TEST_CASE("BH-2b: resolution and FULLSCREEN picked together reach the display")
{
	Game g;
	g.optionsApply(1920, 1080);              // windowed: the window takes the size
	g.toggle(true);
	CHECK(g.drawW() == 1920u); CHECK(g.drawH() == 1080u); CHECK(g.sdl.full); CHECK(g.envFull);
}

TEST_CASE("BH-2c: re-entering fullscreen does not use the previous exclusive size")
{
	Game g;
	g.optionsApply(1920, 1080); g.toggle(true);
	CHECK(g.drawW() == 1920u);
	g.toggle(false);
	g.optionsApply(2560, 1440); g.toggle(true);
	CHECK(g.drawW() == 2560u); CHECK(g.drawH() == 1440u); CHECK(g.sdl.full);
}

TEST_CASE("a mode SDL refuses is not kept: the saved size falls back to the size in effect, also after a restart")
{
	Game g; g.prefW = 1920; g.prefH = 1080; g.prefFull = true;
	g.boot(true); g.applyPrefsReplay();
	g.sdl.refuseSet = true;
	CHECK_FALSE(g.optionsApply(2560, 1440));
	CHECK(g.drawW() == 1920u); CHECK(g.prefW == 1920); CHECK(g.cfgW == 1920); CHECK(g.cfgH == 1080);   // options.cfg restored
	Game restart; restart.prefW = g.cfgW; restart.prefH = g.cfgH; restart.prefFull = true;
	restart.boot(true); restart.applyPrefsReplay();
	CHECK(restart.drawW() == 1920u);
}

TEST_CASE("an advertised mode the driver rejects: SDL reports success, the window is verified, the working mode comes back")
{
	Game g; g.prefW = 1920; g.prefH = 1080; g.prefFull = true;
	g.boot(true); g.applyPrefsReplay();
	g.sdl.driverRejects = true;
	CHECK_FALSE(g.optionsApply(2560, 1440));
	CHECK(g.sdl.full); CHECK(g.drawW() == 1920u); CHECK(g.drawH() == 1080u);
	CHECK(g.prefW == 1920); CHECK(g.cfgW == 1920);
	g.sdl.driverRejects = false;
	g.toggle(false); g.toggle(true);         // the next entry retries the saved (working) size, not the rejected one
	CHECK(g.drawW() == 1920u); CHECK(g.sdl.full);
}

TEST_CASE("startup: a saved size that fits the desktop but is not in the mode list is reconciled once the hook exists")
{
	Game g; g.prefW = 1600; g.prefH = 900; g.prefFull = true; g.save();   // not offered by the display
	g.boot(true);
	CHECK(g.startup.pending);                // held: no preferences or hook exist at creation
	g.applyPrefsReplay();                    // the replay finds the window already fullscreen and skips the entry
	CHECK_FALSE(g.startup.pending);
	CHECK(g.prefW == 3840); CHECK(g.prefH == 2160);
	CHECK(g.cfgW == 3840); CHECK(g.cfgH == 2160);                         // options.cfg no longer holds the rejected size
	CHECK(g.drawW() == 3840u);
}

TEST_CASE("deferred entry that fails reconciles Environment.fullScreen and the saved size, like the immediate toggle")
{
	Game g; g.prefW = 1920; g.prefH = 1080; g.save();
	g.envFull = true; g.prefFull = true;     // requested without foreground ownership: nothing entered yet
	g.sdl.refuseFullscreen = true;           // focus regained, the exclusive transition fails
	g.setHook(); g.savedW = 1920; g.savedH = 1080;
	CHECK_FALSE(g.enter());                  // apply_pending_fullscreen runs the same enter + completion
	CHECK_FALSE(g.sdl.full);
	CHECK_FALSE(g.envFull);                  // reconciled with the real window state
	CHECK(g.prefW == 1280); CHECK(g.cfgW == 1280);
}

TEST_CASE("a size the display does not offer enters at the desktop size and is not kept")
{
	Game g; g.sdl.has1440 = false;
	g.optionsApply(2560, 1440);
	g.toggle(true);
	CHECK(g.drawW() == 3840u);
	CHECK(g.prefW == 3840); CHECK(g.cfgW == 3840); CHECK(g.cfgH == 2160);
}

TEST_CASE("the failure report never overwrites a later pick")
{
	CHECK_FALSE(reconcileSavedSize(1920, 1080, 2560, 1440, 3840, 2160).changed);
	CHECK_FALSE(reconcileSavedSize(2560, 1440, 2560, 1440, 0, 0).changed);
	CHECK(reconcileSavedSize(2560, 1440, 2560, 1440, 1920, 1080).changed);
}

TEST_CASE("fullscreen entry plan: desktop, exclusive, unsupported")
{
	CHECK(planFullscreenEntry(0, 0, 3840, 2160, false) == FullscreenEntry::Desktop);
	CHECK(planFullscreenEntry(3840, 2160, 3840, 2160, true) == FullscreenEntry::Desktop);
	CHECK(planFullscreenEntry(1920, 1080, 3840, 2160, true) == FullscreenEntry::Exclusive);
	CHECK(planFullscreenEntry(1920, 1080, 3840, 2160, false) == FullscreenEntry::Unsupported);
}

TEST_CASE("a logical or video canvas change never resizes the fullscreen surface")
{
	Game g; g.prefW = 1920; g.prefH = 1080; g.prefFull = true;
	g.boot(true); g.applyPrefsReplay();
	// legacy canvas request: the clamp pins the logical size, physical 0,0: no mode change is planned at all
	const ScreenModePlan p = planScreenMode(true, false, 1024, 768, 800, 600);
	CHECK(p.physW == 0); CHECK(p.physH == 0);
	CHECK(g.drawW() == 1920u); CHECK(g.drawH() == 1080u); CHECK(g.sdl.full);
	CHECK(planPhysicalResize(true, false, 1024, 768, 3840, 2160, true) == PhysResizeAction::Keep);
}

TEST_CASE("mode list count comes from the active display and never goes negative")
{
	CHECK(modeListCount(0) == 0);
	CHECK(modeListCount(-1) == 0);       // a failed enumeration
	CHECK(modeListCount(37) == 37);      // active display, not display 0's count
}
