#pragma once
#include <algorithm>
#include <span>

namespace mc2::mover_ammo {

// Pool index an exploding bin may subtract from, or -1 when its cached index is unusable.
inline int explosionPool(int cachedIndex, int pools)
{
	return cachedIndex >= 0 && cachedIndex < pools ? cachedIndex : -1;
}

// Pool slot for a newly met ammo kind with `count` kinds counted, or -1 when it is not added. The unlimited (energy) kind
// always finds a place: past the limit it takes the last counted kind's slot.
inline int newKindSlot(int count, int maxKinds, bool unlimited)
{
	if (count < maxKinds)
		return count;
	return unlimited ? maxKinds - 1 : -1;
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

// The most a refit can bring the pool to: a disabled bin takes no rounds, so its share of maxAmount is gone.
template <class Tally, class Bin>
inline int reachable(const Tally& pool, std::span<Bin> bins)
{
	long long most = pool.curAmount;
	for (const auto& bin : bins)
		if (!bin.disabled && bin.masterID == pool.masterId && bin.amount < bin.startAmount)
			most += bin.startAmount - bin.amount;
	return static_cast<int>(std::min<long long>(most, pool.maxAmount));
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
