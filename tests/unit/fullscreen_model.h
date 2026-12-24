// A model of the window SDL 3.4.20 gives the fullscreen transitions (GameOS/gameos/fullscreen_transition.h). It only answers SDL's questions;
// every decision under test is production code. What it models, from the pinned source:
//   * a window created hidden and fullscreen reports the creation size until it is shown (the flag is pending);
//   * SDL_SetWindowFullscreenMode returns true when the driver update failed, and a failed update leaves a fullscreen window windowed;
//   * a driver can also refuse the exclusive mode when the window is shown or entered;
//   * a slow desktop answers the first size read after a change with the old size.
#pragma once
#include "fullscreen_transition.h"

namespace mc2::present::model {

struct FakeSdl {
	unsigned dW = 3840, dH = 2160;
	float density = 1.0f;
	bool shown = true;
	unsigned createW = 0, createH = 0;       // a hidden fullscreen window reports this until shown
	bool full = false;
	unsigned winW = 1280, winH = 720;
	bool hasMode = false; FsMode mode;
	bool refuseSet = false;                  // SDL_SetWindowFullscreenMode returns false
	unsigned rejectsWidth = 0;               // an exclusive mode of this width: setMode returns true, the update failed, a fullscreen window is left windowed
	bool refuseFullscreen = false;           // SDL_SetWindowFullscreen fails
	bool refuseExclusiveOnShow = false;      // an exclusive mode is refused by the driver when the window is shown or entered: windowed
	bool has1440 = true, has1600 = false, has800 = true;
	bool slowDesktop = false;                // the first drawable read after a change is the old one
	bool lastRejected = false;
	unsigned shownW = 0, shownH = 0;
	unsigned staleW = 0, staleH = 0; int stale = 0;
	int exactCalls = 0, setModeCalls = 0, setFullscreenCalls = 0;

	bool offers(unsigned w, unsigned h) const {
		return (w == 1920 && h == 1080) || (w == 3840 && h == 2160) || (w == 1280 && h == 720) || (w == 2560 && h == 1440 && has1440) ||
		       (w == 1600 && h == 900 && has1600) || (w == 800 && h == 600 && has800);
	}
	unsigned visibleW() const { return full ? (shown ? shownW : createW) : winW; }
	unsigned visibleH() const { return full ? (shown ? shownH : createH) : winH; }
	void refresh() {
		staleW = visibleW(); staleH = visibleH();
		const bool exclusive = hasMode && !lastRejected;
		shownW = exclusive ? mode.w : static_cast<unsigned>(dW * density + 0.5f);   // the desktop is in points; an exclusive mode (asked without high-density modes) is its own pixels
		shownH = exclusive ? mode.h : static_cast<unsigned>(dH * density + 0.5f);
		if (slowDesktop) stale = 1;
	}
	void show() {
		shown = true;
		if (!full) return;
		if (hasMode && !lastRejected && refuseExclusiveOnShow) { full = false; return; }
		refresh();
	}
	bool desktopSize(unsigned* w, unsigned* h) { *w = dW; *h = dH; return true; }
	float pixelDensity() { return density; }
	bool exactMode(unsigned w, unsigned h) { ++exactCalls; return offers(w, h); }
	std::optional<FsMode> getMode() { if (!hasMode) return std::nullopt; return mode; }
	bool setMode(const FsMode* m) {
		++setModeCalls;
		if (refuseSet) return false;
		hasMode = m != nullptr; if (m) mode = *m;
		lastRejected = m && m->w == rejectsWidth;
		if (full && shown) {
			if (lastRejected) full = false;      // the failed update leaves the window windowed
			else refresh();
		}
		return true;
	}
	bool setFullscreen(bool on) {
		++setFullscreenCalls;
		if (on && refuseFullscreen) return false;
		if (on && !full) {
			if (hasMode && !lastRejected && refuseExclusiveOnShow) return true;   // accepted, never shown
			full = true; if (shown) refresh();
		} else if (!on) full = false;
		return true;
	}
	bool isFullscreen() { return full; }
	void drawable(unsigned* w, unsigned* h) {
		if (full && shown && stale > 0) { --stale; *w = staleW; *h = staleH; return; }
		*w = visibleW(); *h = visibleH();
	}
	void sync() {}
	bool leaveFullscreen() { ++leaveCalls; if (refuseLeave) return false; full = false; return true; }
	void setWindowSize(unsigned w, unsigned h) { if (full) return; winW = w; winH = h; ++sizeCalls; }   // SDL drops a size set while fullscreen
	bool refuseLeave = false;
	int leaveCalls = 0, sizeCalls = 0;
};

}  // namespace mc2::present::model
