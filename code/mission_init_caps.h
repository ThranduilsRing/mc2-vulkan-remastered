// Capacity guards for mission init and briefing arrays (Ember hunt-030 H05/H06/H08, hunt-031 H08/H09).
#pragma once
#include <cstddef>
#include <cstdint>

namespace mc2::caps {

// True when one more element fits a fixed array of `cap` entries holding `count`.
inline constexpr bool hasRoom(long count, long cap) { return count >= 0 && count < cap; }

// True when `payloadBytes` holds width*height pixels of `depthBits` each (64-bit math, no overflow).
inline constexpr bool pixelsFit(long payloadBytes, long width, long height, long depthBits)
{
	if (payloadBytes < 0 || width <= 0 || height <= 0 || depthBits <= 0)
		return false;
	const std::int64_t bytes = static_cast<std::int64_t>(width) * height * ((depthBits + 7) / 8);
	return bytes <= payloadBytes;
}

// True when a campaign (SP logistics) launch leaves a fit part out because the logistics lance replaces it: a live player part (commander 0)
// that starts active. An inactive player part is a unit the mission hands the player later (MC1 0102's APC): the lance never stands in for it.
inline constexpr bool lanceReplacesPart(long commanderID, bool destroyed, bool active) { return commanderID == 0 && !destroyed && active; }

} // namespace mc2::caps
