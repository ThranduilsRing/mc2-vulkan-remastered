// LOD pop census (ENGINE-ARCH-02.5, fp-lod slice 1): counts LOD swaps that happen close to the eye.
// WHAT: buildings, trees and mechs note every LOD swap with its eye distance in metres; a window counts the swaps within 50 m (the
// done test's pop radius) per class. WHY: a pilot-height eye (2-10 m) walks through the stock LOD distances that were tuned for the
// tactical camera, so a pop near the eye is the defect to count before any LOD bias is tuned (the next slices). Log only: nothing
// reads the counts for drawing, so the look and the sim are unchanged.
// Thread: notes may come from the sim worker (appearance update) and Main (render); counters are relaxed atomics, the window is
// taken and reset on Main only (take()).
#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace mc2::lodpop {

enum class Kind : int { Building = 0, Tree = 1, Mech = 2 };
inline constexpr int kKinds = 3;
inline constexpr float kNearMeters = 50.0f;   // done test: "no LOD pop within 50 m"

struct Window {
	std::array<std::uint32_t, kKinds> closeToEye{};   // swaps within kNearMeters of the eye
	std::array<std::uint32_t, kKinds> all{};    // every swap (context for the near count)
};

class Census {
public:
	void note(Kind k, float eyeDistanceMeters) {
		const auto i = static_cast<std::size_t>(k);
		all_[i].fetch_add(1u, std::memory_order_relaxed);
		if (eyeDistanceMeters >= 0.0f && eyeDistanceMeters < kNearMeters) close_[i].fetch_add(1u, std::memory_order_relaxed);
	}
	// Main: the counts since the last take, then zero.
	Window take() {
		Window w;
		for (std::size_t i = 0; i < static_cast<std::size_t>(kKinds); ++i) {
			w.closeToEye[i] = close_[i].exchange(0u, std::memory_order_relaxed);
			w.all[i] = all_[i].exchange(0u, std::memory_order_relaxed);
		}
		return w;
	}
private:
	std::array<std::atomic<std::uint32_t>, kKinds> close_{};
	std::array<std::atomic<std::uint32_t>, kKinds> all_{};
};

// The process-wide census the appearance classes note into.
inline Census& census() { static Census c; return c; }

}   // namespace mc2::lodpop
