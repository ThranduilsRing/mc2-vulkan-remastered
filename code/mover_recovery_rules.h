#pragma once
// Pure field-recovery rules for Mover::recover, so tests/unit/test_mech_wreck.cpp can pin them.

namespace mc2::mover_recovery {

// Non-weapon parts always recover as before. A weapon stays down while the body location mounting it is still destroyed.
template <class LocationDestroyed>
inline bool restoreOnRecover(long index, long numOther, long numWeapons, int bodyLocation, LocationDestroyed destroyed)
{
	if (index < 0 || index >= numOther + numWeapons)
		return false;
	if (index < numOther || bodyLocation < 0)
		return true;
	return !destroyed(bodyLocation);
}

}
