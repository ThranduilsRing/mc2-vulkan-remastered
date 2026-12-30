#pragma once

namespace mc2 {

// A mover occupies a cell of a route map only on that map's own movement layer and only while it is not jumping.
inline bool moverBlocksLayer(bool moverIsAir, bool moverIsJumping, bool mapIsAir) {
	return (moverIsAir == mapIsAir) && !moverIsJumping;
}

// Last-step traffic. A path lock alone (a unit passing the final cell) is brief: the mover yields and resumes.
// Every other obstruction that reaches the path end (impassable cell, corner clip, closed gate) cancels the move
// for a new path. The two reachedEnd flags only say that the scan reached the end of the path.
inline bool finalStepRethinksPath(bool pathLocked, bool pathBlocked, bool clippingCorner, bool stepIntoGate,
	bool lockReachedEnd, bool blockReachedEnd) {
	const bool transientLock = pathLocked && !pathBlocked && !clippingCorner && !stepIntoGate;
	return !transientLock && (lockReachedEnd || blockReachedEnd);
}

}
