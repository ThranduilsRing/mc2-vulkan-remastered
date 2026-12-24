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

} // namespace mc2::present
