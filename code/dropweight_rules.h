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

	// Record one purchase for `current`; a ledger left from another mission is dropped first.
	void add(std::string_view current, long price)
	{
		if (mission != current) { count = 0; spent = 0; mission.assign(current); }
		++count;
		spent += price;
	}

	// Undo everything bought for `current`; returns the C-Bills to give back in full.
	long refund(std::string_view current)
	{
		if (mission != current) return 0;
		const long back = spent;
		count = 0;
		spent = 0;
		return back;
	}
};

// The refund drops the limit to the mission's base: refuse it while the lance would then be over the base limit.
inline bool canRefund(int boughtSteps, long currentTons, long baseTons)
{
	return boughtSteps > 0 && !overLimit(currentTons, baseTons);
}

}
