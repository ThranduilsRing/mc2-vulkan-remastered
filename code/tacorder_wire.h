// tacorder_wire.h - pure bit packing for TacticalOrder::pack/unpack (order words stored by warrior_queue and sent over the net).
// No engine dependencies, so tests/unit/test_tacorder_wire.cpp can pin the packed words. Integer in, integer out: callers
// convert enums with std::to_underlying outbound and validate the decoded ints (enum_in_domain) before static_cast inbound.
// Bit-identical to the pre-LG14 shift sequence in tacordr.cpp: fields are OR'd unmasked, exactly as before.
#pragma once

#include <cstdint>

namespace tacorder_wire {

// All 32 bits of word 0 are occupied. Method 3 carries ranged alpha.
constexpr int32_t encode_method(int32_t method, bool alpha) {
	return method < 0 || method > 2 || (alpha && method != 0) ? -1 : alpha ? 3 : method;
}
struct DecodedMethod { int32_t method; bool alpha; };
constexpr DecodedMethod decode_method(int32_t wire) {
	return wire == 3 ? DecodedMethod{0, true} : DecodedMethod{wire, false};
}

inline constexpr int32_t kCodeBits = 5;
inline constexpr int32_t kOriginBits = 2;
inline constexpr int32_t kUnitOrderBits = 1;
inline constexpr int32_t kGroupBits = 16;
inline constexpr int32_t kAttackTypeBits = 2;
inline constexpr int32_t kAttackMethodBits = 2;
inline constexpr int32_t kAttackRangeBits = 3;
inline constexpr uint32_t kCodeMask = 0x1F;
inline constexpr uint32_t kAttackRangeMask = 0x7;
// A GUARD order with no target object packs this code (the "MAJOR HACK FOR GUARD").
inline constexpr int32_t kGuardCode = 10;
inline constexpr int32_t kGuardPointSentinel = 31;
inline constexpr int32_t kFireRangeBias = 4;
// Bits below the target/location prefix of word 1: run, mode, wait, faceObject, obliterate, pursue (1 each) and range (3).
inline constexpr int32_t kWord1TailBits = 9;

// Code as written to the wire: GUARD without a target becomes the sentinel.
constexpr int32_t encode_code(int32_t code, bool hasTarget) {
	return (code == kGuardCode && !hasTarget) ? kGuardPointSentinel : code;
}

struct DecodedCode {
	int32_t code;
	bool guardLocation;
};

// Sentinel normalized BEFORE the caller's domain check.
constexpr DecodedCode decode_code(uint32_t word0) {
	const int32_t raw = static_cast<int32_t>(word0 & kCodeMask);
	if (raw == kGuardPointSentinel)
		return {kGuardCode, true};
	return {raw, false};
}

constexpr bool isObjectTargetOrder(int32_t code) {
	switch (code) {
	case 3:
	case 5:
	case 16:
	case 21:
	case 22:
	case 23:
	case 26:
		return true;
	default:
		return false;
	}
}

constexpr int32_t encode_order_code(int32_t code, bool hasTarget) {
	return isObjectTargetOrder(code) && !hasTarget ? 0 : encode_code(code, hasTarget);
}

constexpr uint32_t pack_word0(int32_t aimLocation, int32_t method, int32_t type, uint32_t groupFlags, bool unitOrder,
                              int32_t origin, int32_t wireCode) {
	uint32_t w = static_cast<uint32_t>(aimLocation + 2);
	w <<= kAttackMethodBits;
	w |= static_cast<uint32_t>(method);
	w <<= kAttackTypeBits;
	w |= static_cast<uint32_t>(type);
	w <<= kGroupBits;
	w |= groupFlags;
	w <<= kUnitOrderBits;
	w |= unitOrder ? 1u : 0u;
	w <<= kOriginBits;
	w |= static_cast<uint32_t>(origin);
	w <<= kCodeBits;
	w |= static_cast<uint32_t>(wireCode);
	return w;
}

constexpr uint32_t pack_word1_tail(bool run, int32_t mode, bool wait, bool faceObject, bool obliterate, bool pursue,
                                   int32_t fireRange) {
	uint32_t w = run ? 1u : 0u;
	w <<= 1;
	w |= static_cast<uint32_t>(mode);
	w <<= 1;
	w |= wait ? 1u : 0u;
	w <<= 1;
	w |= faceObject ? 1u : 0u;
	w <<= 1;
	w |= obliterate ? 1u : 0u;
	w <<= 1;
	w |= pursue ? 1u : 0u;
	w <<= kAttackRangeBits;
	w |= static_cast<uint32_t>(fireRange + kFireRangeBias);
	return w;
}

constexpr int32_t decode_fire_range(uint32_t word1) {
	return static_cast<int32_t>(word1 & kAttackRangeMask) - kFireRangeBias;
}

// Refit stage 1 (move): Advance once the truck is within range and its walk has ended, or within range and stalled; GiveUp/Repath only once the walk has ended out of range.
// Power-down (stage 2) and the truck's opening animation follow from that.
enum class RefitMove { Advance, GiveUp, Repath, Wait };

constexpr RefitMove refit_move_stage(float distance, float range, long stepsLeft, bool pathRequestPending, bool timedOut, bool stalled = false) {
	if (distance < range) {
		// In range the truck drives its path to the end, as the original did; only a truck that has stopped getting closer (blocked, target walking) advances early.
		const bool driving = stepsLeft != 0 || pathRequestPending;
		return (driving && !stalled) ? RefitMove::Wait : RefitMove::Advance;
	}
	if (stepsLeft == 0 && !pathRequestPending)
		return timedOut ? RefitMove::GiveUp : RefitMove::Repath;
	return RefitMove::Wait;
}

// The truck opens (crane, sparks, sound) whenever it refits: `refitting` is set only in stages 2 and 3, which refit_move_stage enters in range, so no second distance test.
constexpr bool refit_truck_opens(uint32_t refitBuddyWID, bool refitting) {
	return refitBuddyWID != 0 && refitting;
}

} // namespace tacorder_wire
