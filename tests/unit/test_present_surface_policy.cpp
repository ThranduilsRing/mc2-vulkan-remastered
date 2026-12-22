// Zero-extent / out-of-date decisions: a minimized window skips the frame and keeps the swapchain, everything else rebuilds.
#include "doctest.h"
#include "present_surface_policy.h"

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

// FULLSCREEN-RES: a window model driven only by the production policies, in the order resize_window / set_window_fullscreen /
// prefs.applyPrefs use them. exW == 0 is the desktop mode. offers/refuses model the display and SDL.
namespace {
struct FsWin {
	static constexpr unsigned dW = 3840, dH = 2160;
	bool full; unsigned w, h, exW = 0, exH = 0;
	unsigned savedW, savedH;                 // gos saved size
	unsigned prefW, prefH;                   // prefs.resolutionX/Y (what options.cfg holds)
	bool refuseExclusive = false;            // SDL_SetWindowFullscreenMode fails
	bool offers1440 = true;                  // the display lists 2560x1440
	bool offered(unsigned rw, unsigned rh) const { return rw == 1920 || rw == 3840 || rw == 1280 || (rw == 2560 && rh == 1440 && offers1440); }
	FsWin(bool f, unsigned sw, unsigned sh) : full(f), w(sw), h(sh), savedW(sw), savedH(sh), prefW(sw), prefH(sh) {}
	unsigned drawW() const { return full ? (exW ? exW : dW) : w; }
	unsigned drawH() const { return full ? (exH ? exH : dH) : h; }
	void onFailure(unsigned rw, unsigned rh) { if (prefW == rw && prefH == rh) { prefW = drawW(); prefH = drawH(); savedW = prefW; savedH = prefH; } }
	bool enter() {                           // enter_fullscreen: saved size becomes the exclusive mode
		const FullscreenEntry p = planFullscreenEntry(savedW, savedH, dW, dH, offered(savedW, savedH));
		bool ok = !(p == FullscreenEntry::Exclusive && refuseExclusive);
		if (ok && p == FullscreenEntry::Exclusive) { exW = savedW; exH = savedH; }
		else if (ok) exW = exH = 0;
		full = true;
		ok = ok && p != FullscreenEntry::Unsupported;
		if (modeOutcome(ok) == ModeOutcome::Rollback) onFailure(savedW, savedH);
		return ok;
	}
	void request(bool options, unsigned rw, unsigned rh, bool wantFull) {
		if (options) { savedW = rw; savedH = rh; }                                   // gos_ApplyOptionsResolution
		else { savedW = prefW; savedH = prefH; }                                     // applyPrefs
		const ScreenModePlan p = planScreenMode(true, options, rw, rh, 800, 600);
		bool applied = true;
		if (p.physW && p.physH) {
			switch (planPhysicalResize(full, p.fullscreenMode, p.physW, p.physH, dW, dH, offered(p.physW, p.physH) && !refuseExclusive)) {
				case PhysResizeAction::SetWindowSize: w = p.physW; h = p.physH; break;
				case PhysResizeAction::DesktopMode: exW = exH = 0; break;
				case PhysResizeAction::DisplayMode: exW = p.physW; exH = p.physH; break;
				case PhysResizeAction::Keep: applied = !p.fullscreenMode; break;
			}
			if (!applied) onFailure(p.physW, p.physH);
		}
		if (!full && wantFull) enter();
		else if (full && !wantFull) full = false;
	}
};
}

TEST_CASE("BH-2a: a saved fullscreen resolution survives a restart")
{
	FsWin boot(true, 1920, 1080);            // create_window seeds the saved size, entry applies it
	boot.enter(); boot.full = false; boot.request(false, 1920, 1080, true);
	CHECK(boot.drawW() == 1920u); CHECK(boot.drawH() == 1080u); CHECK(boot.full);
}

TEST_CASE("BH-2b: resolution and FULLSCREEN picked together reach the display")
{
	FsWin win(false, 1280, 720);
	win.prefW = 1920; win.prefH = 1080;
	win.request(true, 1920, 1080, false);    // OptionsXScreen YES: windowed gets the size
	win.request(false, 1920, 1080, true);    // mission launch: applyPrefs(true)
	CHECK(win.drawW() == 1920u); CHECK(win.drawH() == 1080u); CHECK(win.full);
}

TEST_CASE("BH-2c: re-entering fullscreen does not use the previous exclusive size")
{
	FsWin win(true, 1280, 720);
	win.exW = 1920; win.exH = 1080;          // SDL still holds the old exclusive mode
	win.prefW = 2560; win.prefH = 1440;
	win.request(true, 1920, 1080, true);
	win.request(false, 1920, 1080, false);
	win.prefW = 2560; win.prefH = 1440;
	win.request(true, 2560, 1440, false);
	win.request(false, 2560, 1440, true);
	CHECK(win.drawW() == 2560u); CHECK(win.drawH() == 1440u); CHECK(win.full);
}

TEST_CASE("a mode SDL refuses is not kept: the saved size falls back to the size in effect (also after a restart)")
{
	FsWin win(true, 1920, 1080);
	win.exW = 1920; win.exH = 1080;
	win.refuseExclusive = true;
	win.prefW = 2560; win.prefH = 1440;
	win.request(true, 2560, 1440, true);     // options apply in fullscreen, SDL refuses
	CHECK(win.drawW() == 1920u);
	CHECK(win.prefW == 1920u); CHECK(win.prefH == 1080u);     // options.cfg restored
	FsWin restart(true, win.prefW, win.prefH);                // the next boot reads the restored size
	restart.enter();
	CHECK(restart.drawW() == 1920u);
}

TEST_CASE("a size the display does not offer enters at the desktop size and is not kept")
{
	FsWin win(false, 1280, 720);
	win.offers1440 = false;
	win.prefW = 2560; win.prefH = 1440;
	win.request(true, 2560, 1440, false);
	win.request(false, 2560, 1440, true);
	CHECK(win.drawW() == 3840u);
	CHECK(win.prefW == 3840u); CHECK(win.prefH == 2160u);
	CHECK(modeOutcome(false) == ModeOutcome::Rollback);
	CHECK(modeOutcome(true) == ModeOutcome::Keep);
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
	FsWin win(true, 1920, 1080);
	win.exW = 1920; win.exH = 1080;
	win.request(false, 1024, 768, true);     // legacy canvas request: clamp pins logical, phys 0,0, no mode change
	CHECK(win.drawW() == 1920u); CHECK(win.drawH() == 1080u); CHECK(win.full);
	CHECK(planPhysicalResize(true, false, 1024, 768, 3840, 2160, true) == PhysResizeAction::Keep);
}

TEST_CASE("mode list count comes from the active display and never goes negative")
{
	CHECK(modeListCount(0) == 0);
	CHECK(modeListCount(-1) == 0);       // a failed enumeration
	CHECK(modeListCount(37) == 37);      // active display, not display 0's count
}
