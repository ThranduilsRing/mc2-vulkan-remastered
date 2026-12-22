// FULLSCREEN-RES: the fullscreen transitions (saved size as the exclusive mode, verify, restore) over an injectable window interface.
// Production passes an SDL-backed Ops (gos_render.cpp); the unit tests pass a model of SDL, including a driver that reports success
// and still leaves the window in the wrong state.
//
// Ops requirements:
//   bool desktopSize(unsigned* w, unsigned* h)          the display's desktop mode
//   bool exactMode(unsigned w, unsigned h)              the display lists exactly w x h
//   std::optional<FsMode> getMode()                     the explicit fullscreen mode in effect (nullopt: desktop mode)
//   bool setMode(const Mode* m)                         nullptr = desktop mode; the return value is what SDL reports
//   bool setFullscreen(bool on)
//   bool isFullscreen()
//   void drawable(unsigned* w, unsigned* h)             the drawable in pixels after the change settled
//   void sync()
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

// Sets the exclusive mode for an entry (or the creation of a fullscreen window). Restores the previous mode when SDL refuses.
template <class Ops>
FsApply applySavedFullscreenMode(Ops& ops, unsigned savedW, unsigned savedH) {
	unsigned deskW = 0, deskH = 0;
	ops.desktopSize(&deskW, &deskH);
	const bool offered = savedW && savedH && ops.exactMode(savedW, savedH);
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
};

// The size the drawable must have after a successful change to `target` (nullptr: the desktop mode).
inline bool drawableMatches(const FsMode* target, unsigned deskW, unsigned deskH, unsigned dw, unsigned dh) {
	return target ? (dw == target->w && dh == target->h) : (dw == deskW && dh == deskH);
}

// A change to an already-fullscreen window (options apply). SDL 3.4 discards the driver failure of SDL_UpdateFullscreenMode and
// returns true, so the result is verified from the window itself: still fullscreen, drawable equals the target. On a mismatch the
// previous mode is restored and re-verified, and the failure is reported.
template <class Ops>
FsResult changeFullscreenMode(Ops& ops, const FsMode* target) {
	unsigned deskW = 0, deskH = 0;
	ops.desktopSize(&deskW, &deskH);
	const std::optional<FsMode> prev = ops.getMode();
	FsResult r;
	const bool reported = ops.setMode(target);
	ops.sync();
	ops.drawable(&r.drawW, &r.drawH);
	r.fullscreen = ops.isFullscreen();
	r.ok = reported && r.fullscreen && drawableMatches(target, deskW, deskH, r.drawW, r.drawH);
	if (!r.ok) {
		ops.setMode(prev ? &*prev : nullptr);
		ops.sync();
		ops.drawable(&r.drawW, &r.drawH);
		r.fullscreen = ops.isFullscreen();
	}
	return r;
}

// Enter fullscreen from a window at the saved size. ok only when the window is fullscreen at the saved size (exclusive) or the
// desktop size (a Desktop plan). A refused mode, an unoffered size, a failed SetWindowFullscreen, or a drawable that is not the
// planned size are failures; the previous mode is restored.
template <class Ops>
FsResult enterFullscreen(Ops& ops, unsigned savedW, unsigned savedH) {
	unsigned deskW = 0, deskH = 0;
	ops.desktopSize(&deskW, &deskH);
	const FsApply a = applySavedFullscreenMode(ops, savedW, savedH);
	FsResult r;
	const bool entered = ops.setFullscreen(true);
	ops.sync();
	ops.drawable(&r.drawW, &r.drawH);
	r.fullscreen = ops.isFullscreen();
	const FsMode want{savedW, savedH};
	const bool sizeOk = a.plan == FullscreenEntry::Exclusive ? drawableMatches(&want, deskW, deskH, r.drawW, r.drawH)
	                                                        : drawableMatches(nullptr, deskW, deskH, r.drawW, r.drawH);
	r.ok = a.ok && entered && r.fullscreen && sizeOk;
	if (!r.ok && a.plan == FullscreenEntry::Exclusive && a.setReturned) {
		// The exclusive mode was accepted by SDL but not shown: do not leave it set for the next entry to retry.
		ops.setMode(nullptr);
		ops.sync();
		ops.drawable(&r.drawW, &r.drawH);
		r.fullscreen = ops.isFullscreen();
	}
	return r;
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
	c.drawW = r.drawW; c.drawH = r.drawH;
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
	template <class Hook>
	void deliver(Hook&& hook) { if (!pending) return; pending = false; hook(refusedW, refusedH, drawW, drawH); }
};

} // namespace mc2::present
