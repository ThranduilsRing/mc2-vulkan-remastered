// GH-53: pure policy for the two selection/capture-cursor defects found after quickload.
#pragma once
#include "../mclib/dobjclass.h"
#include "mover_move_type.h"

namespace mc2cursor {

enum class CaptureVerdict { None, Capture, XCapture };

inline bool isGroundCapturer(ObjectClass objectClass, long moveType)
{
	return (objectClass == BATTLEMECH || objectClass == GROUNDVEHICLE) && moveType == MOVETYPE_GROUND;
}

struct CaptureCandidate {
	bool ground;		// BATTLEMECH or GROUNDVEHICLE with MOVETYPE_GROUND
	bool blocked;		// target->getCaptureBlocker(unit) is set
};

// Mirrors the click rule in missiongui_orders.cpp: any selected unit that is not a ground unit, or that
// is blocked, rejects the capture. The verdict must not depend on roster order, so stop at the first
// invalidating unit instead of letting a later valid unit overwrite it.
template <typename It>
CaptureVerdict captureVerdict(It first, It last)
{
	CaptureVerdict verdict = CaptureVerdict::None;
	for (; first != last; ++first) {
		if (first->ground && !first->blocked) {
			verdict = CaptureVerdict::Capture;
			continue;
		}
		return CaptureVerdict::XCapture;
	}
	return verdict;
}

// A fresh mission selects every home mover; a quickload keeps the selection the objects just restored.
template <typename It>
void applyInitSelection(It first, It last, bool preserveSelection)
{
	if (preserveSelection)
		return;
	for (; first != last; ++first)
		first->setSelected(1);
}

} // namespace mc2cursor
