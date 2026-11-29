// Drop-weight rules (MC2X-style "buy drop weight"): the price curve, the over-limit gate and the per-mission purchase ledger.
// All balance constants live here; the campaign stores one ledger (count, C-Bills spent, the mission it applies to).
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

namespace dropweight {

// The lance weight warning is always active; offer its remedy in single-player.
inline bool purchaseAvailable(bool multiplayer) { return !multiplayer; }

inline constexpr int    kTonsPerPurchase = 5;       // drop weight added per purchase
inline constexpr double kBasePrice       = 5000.0;  // C-Bills for the first purchase (owner 11-28: the first +5 t is about 5k)
inline constexpr double kLogK            = 0.75;    // growth: base * (1 + k * ln(1 + n))

// Price of the next purchase when n purchases were already made, rounded to 100 C-Bills.
inline long priceForNext(int n)
{
	const double p = kBasePrice * (1.0 + kLogK * std::log(1.0 + std::max(n, 0)));
	return static_cast<long>(std::floor(p / 100.0 + 0.5)) * 100L;
}

// The C-Bills n purchases cost from the first one: a loaded ledger's `spent` is clamped to it.
inline long priceSum(int n)
{
	long sum = 0;
	for (int i = 0; i < n; ++i) sum += priceForNext(i);
	return sum;
}

// Saves before 11-29 kept bought weight for the rest of the campaign at the first curve (first purchase 25,000) and named no mission:
// loading one refunds what those purchases cost.
inline long legacyPriceSum(int n)
{
	long sum = 0;
	for (int i = 0; i < n; ++i)
		sum += static_cast<long>(std::floor(250.0 * (1.0 + kLogK * std::log(1.0 + i)) + 0.5)) * 100L;
	return sum;
}

// The lance is never trimmed for the player: over the limit only blocks the screen buttons.
inline bool overLimit(long currentTons, long maxTons) { return currentTons > maxTons; }

// Bought weight applies to ONE mission (owner 11-28): the ledger remembers which mission it was bought for and reads as empty in any other,
// so the next mission's logistics starts at 0 with no explicit reset hook.
struct Ledger
{
	int         count = 0;	// +5 t steps bought for `mission`
	long        spent = 0;	// C-Bills paid for them (the refund)
	std::string mission;

	int countFor(std::string_view current) const { return mission == current ? count : 0; }
	long spentFor(std::string_view current) const { return mission == current ? spent : 0; }

	// Record one purchase for `current`. A ledger left from another mission is refunded first: returns those C-Bills to give back.
	[[nodiscard]] long add(std::string_view current, long price)
	{
		long back = 0;
		if (mission != current) { back = spent; count = 0; spent = 0; mission.assign(current); }
		++count;
		spent += price;
		return back;
	}

	// Undo the LAST +5 t step bought for `current` (the -5 T button): returns what that step cost, never more than was paid.
	// The first step (count 1) returns everything left, so nothing is stranded.
	long refundLast(std::string_view current)
	{
		if (mission != current || count <= 0) return 0;
		const long back = count == 1 ? spent : std::min(spent, priceForNext(count - 1));
		--count;
		spent -= back;
		return back;
	}

	// Undo everything bought for `current` (the mission is left): returns the C-Bills to give back in full.
	long refund(std::string_view current)
	{
		if (mission != current) return 0;
		const long back = spent;
		count = 0;
		spent = 0;
		return back;
	}
};

// -5 T is offered while a step is bought and the lance still fits the limit once that step is gone.
inline bool canRefundStep(int boughtSteps, long currentTons, long maxTons, long tonsPerStep)
{
	return boughtSteps > 0 && !overLimit(currentTons, maxTons - tonsPerStep);
}

}
