// FULLSCREEN-RES: the fullscreen transitions (saved size as the exclusive mode, verify, restore) over an injectable window interface.
// Production passes an SDL-backed Ops (gos_render.cpp); the unit tests pass a model of SDL, including a driver that reports success
// and still leaves the window in the wrong state.
//
// Ops requirements:
//   bool desktopSize(unsigned* w, unsigned* h)          the display's desktop mode (points)
//   float pixelDensity()                                drawable pixels per desktop point (1 on Windows)
//   bool exactMode(unsigned w, unsigned h)              the display lists exactly w x h (reads the whole mode list: ask only when needed)
//   std::optional<FsMode> getMode()                     the explicit fullscreen mode in effect (nullopt: desktop mode)
//   bool setMode(const Mode* m)                         nullptr = desktop mode; the return value is what SDL reports
//   bool setFullscreen(bool on)
//   bool isFullscreen()
//   void drawable(unsigned* w, unsigned* h)             the drawable in pixels after the change settled
//   void sync()
//   void show()                                         the hidden window is shown (SDL_ShowWindow)
//
// How the pinned SDL 3.4.20 behaves, and what these templates rely on:
//   * A window created hidden and fullscreen keeps the flag in pending_flags; SDL_GetWindowFlags returns flags | pending_flags, so the flag
//     reads true while the client size is still the creation size. Only after SDL_ShowWindow + SDL_SyncWindow is the size real.
//   * SDL_SetWindowFullscreenMode discards the failure of SDL_UpdateFullscreenMode and returns true. A failed update can leave the
//     window windowed, so a restored mode alone does not restore the state: every result is read from the window itself.
//   * An exact mode that SDL does not list is never taken; a mode carries its display and that display wins over the window's.
//   * The desktop mode is in points on Wayland and macOS; the drawable is in pixels.
//   * On X11 SDL_SyncWindow gives up after a short wait and may return false on a slow desktop: a mismatch is read once more.
#pragma once
#include "present_surface_policy.h"
#include "window_mode.h"
#include <atomic>
#include <cstdint>
#include <optional>

namespace mc2::present {

struct FsMode { unsigned w = 0, h = 0; };

struct FsApply {
	bool ok = false;                 // the saved size is the mode in effect
	FullscreenEntry plan = FullscreenEntry::Desktop;
	bool setReturned = false;        // what SDL_SetWindowFullscreenMode reported
};

// Sets the exclusive mode for an entry (or the creation of a fullscreen window). Restores the previous mode when SDL refuses. The mode list
// is read only when the saved size is neither absent, nor the desktop, nor larger than it.
template <class Ops>
FsApply applySavedFullscreenMode(Ops& ops, unsigned savedW, unsigned savedH) {
	unsigned deskW = 0, deskH = 0;
	ops.desktopSize(&deskW, &deskH);
	const bool offered = entryNeedsModeList(savedW, savedH, deskW, deskH) && ops.exactMode(savedW, savedH);
	FsApply r;
	r.plan = planFullscreenEntry(savedW, savedH, deskW, deskH, offered);
	const std::optional<FsMode> prev = ops.getMode();
	FsMode want{savedW, savedH};
	r.setReturned = ops.setMode(r.plan == FullscreenEntry::Exclusive ? &want : nullptr);
	if (!r.setReturned) ops.setMode(prev ? &*prev : nullptr);
	r.ok = r.setReturned && r.plan != FullscreenEntry::Unsupported;
	return r;
}

struct FsResult {
	bool ok = false;
	bool fullscreen = false;         // the real state after the call
	unsigned drawW = 0, drawH = 0;   // the drawable really in effect
	bool beforeFullscreen = false;   // what was read before a fallback to desktop fullscreen replaced it (diagnosis)
	unsigned beforeW = 0, beforeH = 0;
};

// The size the drawable must have after a successful change to `target` (nullptr: the desktop mode, scaled to pixels).
inline bool drawableMatches(const FsMode* target, unsigned deskW, unsigned deskH, float density, unsigned dw, unsigned dh) {
	// The desktop mode is in points; an exclusive mode is asked without high-density modes, so its drawable is the mode's own size.
	return target ? (dw == target->w && dh == target->h) : (dw == desktopPixels(deskW, density) && dh == desktopPixels(deskH, density));
}

template <class Ops>
void readWindow(Ops& ops, FsResult& r) {
	ops.sync();
	ops.drawable(&r.drawW, &r.drawH);
	r.fullscreen = ops.isFullscreen();
}

// Put the window back in desktop fullscreen after a refused or failed exclusive attempt: desktop mode, and fullscreen again when the failed
// update left the window windowed. The state is read from the window.
template <class Ops>
void fallBackToDesktopFullscreen(Ops& ops, FsResult& r) {
	ops.setMode(nullptr);
	if (!ops.isFullscreen()) ops.setFullscreen(true);
	readWindow(ops, r);
}

// A change to an already-fullscreen window (options apply). SDL 3.4 discards the driver failure of SDL_UpdateFullscreenMode and
// returns true, so the result is verified from the window itself: still fullscreen, drawable equals the target. On a mismatch the
// previous mode and the fullscreen state are restored and re-verified, and the failure is reported.
template <class Ops>
FsResult changeFullscreenMode(Ops& ops, const FsMode* target) {
	unsigned deskW = 0, deskH = 0;
	ops.desktopSize(&deskW, &deskH);
	const float density = ops.pixelDensity();
	const std::optional<FsMode> prev = ops.getMode();
	FsResult r;
	const bool reported = ops.setMode(target);
	readWindow(ops, r);
	if (!(r.fullscreen && drawableMatches(target, deskW, deskH, density, r.drawW, r.drawH))) readWindow(ops, r);   // a slow desktop: look once more
	r.ok = reported && r.fullscreen && drawableMatches(target, deskW, deskH, density, r.drawW, r.drawH);
	if (!r.ok) {
		r.beforeFullscreen = r.fullscreen; r.beforeW = r.drawW; r.beforeH = r.drawH;
		ops.setMode(prev ? &*prev : nullptr);
		if (!ops.isFullscreen()) ops.setFullscreen(true);   // the failed update can leave the window windowed: the mode alone does not bring it back
		readWindow(ops, r);
	}
	return r;
}

// The state after an entry (a toggle, a deferred entry, or the window shown at boot) is read from the window and judged. ok only when the window is
// fullscreen at the saved size (Exclusive plan) or the desktop size (Desktop plan, nothing refused). A refused mode, an unoffered size, a failed
// SetWindowFullscreen or a drawable that is not the planned size fall back to desktop fullscreen, and ok stays false.
template <class Ops>
FsResult settleEntry(Ops& ops, const FsApply& a, bool entered, unsigned savedW, unsigned savedH) {
	unsigned deskW = 0, deskH = 0;
	ops.desktopSize(&deskW, &deskH);
	const float density = ops.pixelDensity();
	const FsMode want{savedW, savedH};
	const FsMode* target = a.plan == FullscreenEntry::Exclusive ? &want : nullptr;
	FsResult r;
	readWindow(ops, r);
	if (!(r.fullscreen && drawableMatches(target, deskW, deskH, density, r.drawW, r.drawH))) readWindow(ops, r);   // a slow desktop: look once more
	const bool sizeOk = r.fullscreen && drawableMatches(target, deskW, deskH, density, r.drawW, r.drawH);
	r.ok = a.ok && entered && sizeOk;
	// Not in the state the plan named: the exclusive mode was refused or never shown. Desktop fullscreen is the state a player expects (main
	// gave it); the mode is not left set for the next entry to retry.
	if (!r.ok && (a.plan == FullscreenEntry::Exclusive || !sizeOk)) {
		r.beforeFullscreen = r.fullscreen; r.beforeW = r.drawW; r.beforeH = r.drawH;
		fallBackToDesktopFullscreen(ops, r);
	}
	return r;
}

// Enter fullscreen from a window at the saved size.
template <class Ops>
FsResult enterFullscreen(Ops& ops, unsigned savedW, unsigned savedH) {
	const FsApply a = applySavedFullscreenMode(ops, savedW, savedH);
	const bool entered = ops.setFullscreen(true);
	return settleEntry(ops, a, entered, savedW, savedH);
}

// Completion of any fullscreen request (immediate toggle, deferred entry, boot replay): a failure reports what is really in
// effect to the saved-setting owner and reconciles the optimistic Environment flag with the window. One path for all of them.
struct FsCompletion {
	bool report = false;                 // call the failure hook
	bool reconcileEnvironment = false;   // Environment.fullScreen must be set to `fullscreen`
	bool fullscreen = false;
	unsigned drawW = 0, drawH = 0;
};
constexpr FsCompletion completeFullscreenRequest(bool wantFullscreen, const FsResult& r) {
	FsCompletion c;
	c.fullscreen = r.fullscreen;
	// A window that is not fullscreen reports no size: its client size is not a resolution the player picked.
	c.drawW = r.fullscreen ? r.drawW : 0; c.drawH = r.fullscreen ? r.drawH : 0;
	if (modeOutcome(r.ok) == ModeOutcome::Rollback) {
		c.report = true;
		c.reconcileEnvironment = (r.fullscreen != wantFullscreen);
	}
	return c;
}

// The saved resolution after a failure report: the size really in effect replaces the unapplied one, only when the setting still
// holds the refused size (a later pick is not overwritten). `changed` false: leave it alone.
struct SavedSize { bool changed = false; long w = 0, h = 0; };
constexpr SavedSize reconcileSavedSize(long prefW, long prefH, unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH) {
	SavedSize s;
	if (drawW == 0 || drawH == 0) return s;
	if (static_cast<unsigned>(prefW) != refusedW || static_cast<unsigned>(prefH) != refusedH) return s;
	if (refusedW == drawW && refusedH == drawH) return s;
	s.changed = true; s.w = static_cast<long>(drawW); s.h = static_cast<long>(drawH);
	return s;
}

// A failure at window creation happens before preferences and the failure hook exist: it is held and delivered when the hook is set.
struct StartupFailure {
	bool pending = false;
	unsigned refusedW = 0, refusedH = 0, drawW = 0, drawH = 0;
	void hold(unsigned rw, unsigned rh, unsigned dw, unsigned dh) { pending = true; refusedW = rw; refusedH = rh; drawW = dw; drawH = dh; }
	void hold(unsigned rw, unsigned rh, const FsResult& r) { hold(rw, rh, r.fullscreen ? r.drawW : 0, r.fullscreen ? r.drawH : 0); }
	template <class Hook>
	void deliver(Hook&& hook) { if (!pending) return; pending = false; hook(refusedW, refusedH, drawW, drawH); }
};

// What the renderer does for a fullscreen request, over Ops (SDL, or the model of it) and a Sink (the owner of the saved setting). gos_render.cpp's
// resize_window / set_window_fullscreen / apply_pending_fullscreen are thin wrappers around these three, so the unit tests run the same decisions.
//   Ops (more):  void setWindowSize(w, h)   a windowed window takes the size;   bool leaveFullscreen()
//   Sink:        void report(refusedW, refusedH, drawW, drawH)   the saved-setting owner restores what is really in effect
//                void setEnvironmentFullscreen(bool)             Environment.fullScreen, set optimistically by the request, is reconciled
//                void log(const char* what, w, h, const FsResult&)   the [FULLSCREEN_MODE v1] line
template <class Ops, class Sink>
struct FsController {
	Ops& ops;
	Sink& sink;
	unsigned savedW, savedH;          // the saved pick (0,0 = desktop size)
	unsigned& leaveW; unsigned& leaveH;   // a size picked while fullscreen: SDL drops a size set then, so the window takes it on leaving

	void complete(bool wantFullscreen, const FsResult& r) {
		const FsCompletion c = completeFullscreenRequest(wantFullscreen, r);
		if (c.reconcileEnvironment) sink.setEnvironmentFullscreen(c.fullscreen);
		if (c.report) sink.report(savedW, savedH, c.drawW, c.drawH);
	}
	// enter_fullscreen: toggle, deferred entry and the boot replay all come here.
	bool enter() {
		const FsResult r = enterFullscreen(ops, savedW, savedH);
		sink.log("entered", savedW, savedH, r);
		complete(true, r);
		return r.ok;
	}
	// resize_window: a windowed window takes the size, a fullscreen one changes its display mode for an options apply. False when the change
	// did not take; the failure is reported with what the window really is (a window that is not fullscreen reports no size), and a size that
	// did not take is not kept for the next leave.
	bool resize(unsigned w, unsigned h, bool fullscreenMode) {
		const bool fullscreen = ops.isFullscreen();
		unsigned deskW = 0, deskH = 0;
		bool offered = false;
		if (fullscreen && fullscreenMode) {
			ops.desktopSize(&deskW, &deskH);
			offered = ops.exactMode(w, h);
			leaveW = w; leaveH = h;
		}
		bool applied = true;
		const PhysResizeAction action = planPhysicalResize(fullscreen, fullscreenMode, w, h, deskW, deskH, offered);
		switch (action) {
			case PhysResizeAction::SetWindowSize:
				ops.setWindowSize(w, h);
				leaveW = leaveH = 0;
				break;
			case PhysResizeAction::DesktopMode:
			case PhysResizeAction::DisplayMode: {
				const FsMode want{w, h};
				const FsResult r = changeFullscreenMode(ops, action == PhysResizeAction::DesktopMode ? nullptr : &want);
				sink.log("request", w, h, r);
				applied = r.ok;
				if (!r.ok) {
					leaveW = leaveH = 0;
					if (!r.fullscreen) sink.setEnvironmentFullscreen(false);
					sink.report(w, h, r.fullscreen ? r.drawW : 0, r.fullscreen ? r.drawH : 0);
				}
				break;
			}
			case PhysResizeAction::Keep:
				if (fullscreenMode) {   // an options apply of a size the display does not offer
					applied = false;
					leaveW = leaveH = 0;
					unsigned dw = 0, dh = 0;
					ops.drawable(&dw, &dh);
					sink.report(w, h, fullscreen ? dw : 0, fullscreen ? dh : 0);
				}
				break;
		}
		return applied;
	}
	// set_window_fullscreen after the offscreen and deferral decisions: the state change itself. False when it failed.
	bool setFullscreen(bool want) {
		if (!graphics::needs_fullscreen_change(ops.isFullscreen(), want)) return true;
		if (want) return enter();
		if (!ops.leaveFullscreen()) return false;
		if (leaveW && leaveH) { ops.setWindowSize(leaveW, leaveH); leaveW = leaveH = 0; }
		return true;
	}
	// apply_pending_fullscreen once the window owns the foreground: the same entry as the immediate toggle.
	bool applyPending() { return graphics::needs_fullscreen_change(ops.isFullscreen(), true) ? enter() : true; }
};

// Window creation: only a window created fullscreen applies the saved size (a windowed start sets no mode and reads no mode list).
template <class Ops>
FsApply applyAtCreation(Ops& ops, bool createdFullscreen, unsigned savedW, unsigned savedH) {
	return createdFullscreen ? applySavedFullscreenMode(ops, savedW, savedH) : FsApply{};
}

// The window of a fullscreen start, judged after it is shown (before that the drawable is only the creation size). `created` is what
// applyAtCreation returned. A failure is held (creation runs before preferences and the hook exist).
template <class Ops>
FsResult verifyBootFullscreen(Ops& ops, const FsApply& created, unsigned savedW, unsigned savedH, StartupFailure& startup) {
	const FsResult r = settleEntry(ops, created, true, savedW, savedH);
	if (!r.ok) startup.hold(savedW, savedH, r);
	return r;
}

// The failure hook of the saved-setting owner and the failure a creation-time refusal holds for it (creation and the first show run before
// preferences exist, so the hook is set later and the held failure is delivered then).
struct FailureRelay {
	using Hook = void (*)(unsigned, unsigned, unsigned, unsigned);
	std::atomic<Hook> hook{nullptr};
	StartupFailure startup;
	void setHook(Hook h) { hook = h; if (h) startup.deliver(h); }
	void report(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH) { if (auto h = hook.load()) h(refusedW, refusedH, drawW, drawH); }
	void deliverHeld() { if (auto h = hook.load()) startup.deliver(h); }
};

// The first show of the window: only now is a fullscreen start's size real, so it is judged here, and a failure is delivered to the hook when
// one exists (otherwise it is held for setHook).
template <class Ops>
FsResult showBootWindow(Ops& ops, bool createdFullscreen, const FsApply& created, unsigned savedW, unsigned savedH, FailureRelay& relay) {
	ops.show();
	FsResult r;
	r.ok = true;
	if (!createdFullscreen) return r;
	r = verifyBootFullscreen(ops, created, savedW, savedH, relay.startup);
	if (!r.ok) relay.deliverHeld();
	return r;
}

// Everything the renderer keeps for fullscreen, in one object: the saved size every entry applies, the size to give the window when it leaves
// fullscreen, the failure relay, and the creation-time state of a fullscreen start. gos_render.cpp owns one (g_fs) and every entry point is a call on
// it; the unit tests own one per simulated run and make the same calls, so the glue is not copied.
struct FsState {
	std::atomic<unsigned> savedW{0}, savedH{0};   // gos_SetSavedResolution (0,0 = desktop size)
	unsigned leaveW = 0, leaveH = 0;
	bool bootFullscreen = false;                  // the window was created fullscreen: judged once, when it is first shown
	FsApply bootApply;
	FailureRelay relay;                           // creation runs before preferences exist: a refusal is held until the hook is set

	void setSavedSize(unsigned w, unsigned h) { savedW = w; savedH = h; }
	void setModeFailureHook(FailureRelay::Hook h) { relay.setHook(h); }
	void reportFailure(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH) { relay.report(refusedW, refusedH, drawW, drawH); }

	// create_window: the startup pick is the saved size; a window created fullscreen applies it as the exclusive mode (pending until shown).
	template <class Ops>
	void createWindow(Ops& ops, bool createdFullscreen, unsigned startupW, unsigned startupH) {
		setSavedSize(startupW, startupH);
		bootFullscreen = createdFullscreen;
		if (createdFullscreen) bootApply = applyAtCreation(ops, true, savedW, savedH);
	}
	// show_window: the first show. `judged` says whether a fullscreen start was verified (and the result is meaningful).
	template <class Ops>
	FsResult showWindow(Ops& ops, bool& judged) {
		judged = bootFullscreen;
		bootFullscreen = false;
		return showBootWindow(ops, judged, bootApply, savedW, savedH, relay);
	}
	// resize_window, set_window_fullscreen and apply_pending_fullscreen each build the controller from the current state.
	template <class Ops, class Sink>
	FsController<Ops, Sink> controller(Ops& ops, Sink& sink) { return FsController<Ops, Sink>{ops, sink, savedW, savedH, leaveW, leaveH}; }
};

} // namespace mc2::present
