#pragma once
// Pure ammo-pool rules for Mover::ammoExplosion and Mover::Load, so tests/unit/test_mover_ammo_rules.cpp can pin them.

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

}
