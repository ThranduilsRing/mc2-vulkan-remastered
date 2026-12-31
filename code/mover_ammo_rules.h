#pragma once
#include <algorithm>
#include <span>

namespace mc2::mover_ammo {

// Pool index an exploding bin may subtract from, or -1 when its cached index is unusable.
inline int explosionPool(int cachedIndex, int pools)
{
	return cachedIndex >= 0 && cachedIndex < pools ? cachedIndex : -1;
}

// A saved bin keeps a valid cached pool; otherwise it is relinked by master id and stays -1 when no pool matches.
template <class PoolMasterId>
inline int relinkBin(int cachedIndex, int pools, long binMasterId, PoolMasterId poolMasterId)
{
	if (cachedIndex >= 0 && cachedIndex < pools)
		return cachedIndex;
	for (int pool = 0; pool < pools; ++pool)
		if (poolMasterId(pool) == binMasterId)
			return pool;
	return -1;
}

// A cycle must buy at least one whole round. Explosions use the bin, firing uses the pool.
template <class Tally, class Bin>
inline void rearm(Tally& pool, int index, std::span<Bin> bins, float rate, float share, float& supply)
{
	if (!(rate > 0) || !(share > 0) || supply < 1.0f / rate)
		return;
	const float budget = std::min(supply, std::max(share, 1.0f / rate));
	const float rounds = std::min<float>(pool.maxAmount - pool.curAmount, std::max(1.0f, budget * rate));
	int left = static_cast<int>(rounds);
	for (auto& bin : bins) {
		if (!left) break;
		if (bin.disabled || bin.masterID != pool.masterId || bin.amount >= bin.startAmount) continue;
		const int added = std::min(left, bin.startAmount - bin.amount);
		bin.amount += added;
		bin.ammoIndex = static_cast<short>(index);
		pool.curAmount += added;
		left -= added;
	}
	// Keep the normal cycle price unless the available bins limited the refill.
	const float filled = left ? static_cast<int>(rounds) - left : rounds;
	supply -= std::min(budget, filled / rate);
}

}
