// Capacity guards for mission init and briefing arrays (Ember hunt-030 H05/H06/H08, hunt-031 H08/H09).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <limits>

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

// The consumer (mc2::textures::fromPixels) copies width x width x 4 bytes whatever the header's height and depth say.
inline constexpr bool thumbnailFits(long payloadBytes, long width, long height, long depthBits)
{
	return pixelsFit(payloadBytes, width, height, depthBits) && pixelsFit(payloadBytes, width, width, 32);
}

// "f[2] Short" style arrays: the reader reports success even when fewer than the requested elements were present,
// so the buffer is pre-set to this sentinel and both elements must have been overwritten.
inline constexpr float kUnsetSpan = std::numeric_limits<float>::quiet_NaN();
inline bool weaponSpanLoaded(bool readOk, const float (&span)[2])
{
	return readOk && std::isfinite(span[0]) && std::isfinite(span[1]);
}

// Writes the band: the file's span when both elements loaded, else the built-in one (never the previous mission's).
inline bool applyWeaponSpan(float (&band)[2], const float (&builtIn)[2], bool readOk, const float (&span)[2])
{
	const bool loaded = weaponSpanLoaded(readOk, span);
	band[0] = loaded ? span[0] : builtIn[0];
	band[1] = loaded ? span[1] : builtIn[1];
	return loaded;
}

// Where a Short / Medium / Long attack order stands, in meters. `ordered` is the content's own distance (gamesys.fit [WeaponRanges]
// "f[3] OrderRanges"); 0 = the key is absent: half the width of the band, MC2's rule. A unit whose weapons reach less than
// `ordered` stands at `ownReach` instead, or it would stand there and never fire.
inline float orderDistance(float ordered, const float (&band)[2], float ownReach)
{
	if (!(ordered > 0.0f))
		return static_cast<float>((band[1] - band[0]) / 2.0);
	return ownReach > 0.0f && ownReach < ordered ? ownReach : ordered;
}

// [Squads] SquadN= overrides index alternatives[override - 1]; 0 (none) .. maxAlternatives are the only usable values.
inline constexpr bool squadOverrideUsable(unsigned long value, long maxAlternatives)
{
	return maxAlternatives >= 0 && value <= static_cast<unsigned long>(maxAlternatives);
}

// A warrior-table slot may be handed to a mover only when newWarrior() reserved it (setup() allocates every entry).
template <class Warrior>
inline constexpr bool warriorSlotInUse(const Warrior* slot) { return slot != nullptr && slot->isUsed(); }

// Reserved pilot slot: released on scope exit unless the mover took ownership.
template <class T, class Free>
class SlotLease {
public:
	SlotLease(T* slot, Free release) : slot_(slot), release_(release) {}
	SlotLease(const SlotLease&) = delete;
	SlotLease& operator=(const SlotLease&) = delete;
	~SlotLease() { if (slot_) release_(slot_); }
	void commit() { slot_ = nullptr; }
private:
	T* slot_;
	Free release_;
};

// A Mates list can hold zero holes (deleted or reassigned group members keep later slots):
// scan every slot and apply each valid part id.
template <class Valid, class Apply>
inline void forEachGroupMate(const long* groupMates, long count, long numParts, Valid valid, Apply apply)
{
	for (long slot = 0; slot < count; ++slot) {
		const long mate = groupMates[slot];
		if (mate > 0 && mate <= numParts && valid(mate))
			apply(slot, mate);
	}
}

// The mouse is in the 800x600 logical canvas; button and tab hit rects are screen pixels: screen = origin + mouse * scale.
struct ScreenPoint { float x; float y; };
inline constexpr ScreenPoint canvasMouseToScreen(long mouseX, long mouseY, float scaleX, float scaleY, float originX, float originY)
{
	return { originX + static_cast<float>(mouseX) * scaleX, originY + static_cast<float>(mouseY) * scaleY };
}

} // namespace mc2::caps
