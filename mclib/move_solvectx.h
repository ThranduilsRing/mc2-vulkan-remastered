//***************************************************************************
//
//	move_solvectx.h -- explicit path query and solver scratch for the MoveMap A* solvers
//
//	PathQuery is a value: the caller builds it and hands it to calcPath/calcPathJUMP/calcEscapePath.
//	The solver reads only the query it was given (it used to read caller-staged file-static globals).
//
//	SolverScratch owns the per-solve working state that is not the node grid: the OPEN list and
//	the per-solve cost cutoff and jump flag. A solve takes a SolverScratch by reference, so two
//	scratches on one prepared grid give identical results; nothing here is a global or a static.
//
//***************************************************************************
#pragma once

#include "open_heap.h"

namespace mc2_move {

struct PathQuery {
	// Jump moves replace the step cost instead of adding to it (elementals closing on a target).
	bool jumpOnBlocked = false;
	// The mover's effective jump range in world units (jets, Long Jump included); 0 leaves jump offsets unlimited.
	float jumpRange = 0.0f;
};

struct SolverScratch {
	mc2::OpenHeap openHeap;       // OPEN list; each solve clears it before use
	long maxHPrime = 1000;        // hPrime ceiling, set at the top of each solve
	bool jumpOnBlocked = false;   // the query's flag, copied at the top of each solve
	float jumpRangeCellsSq = 0.0f; // the query's jump range as squared cells, 0 = unlimited

	// A jump-only offset (dir > 7) is legal only inside the rated horizontal range.
	bool jumpOffsetInRange (int dr, int dc) const {
		return (jumpRangeCellsSq <= 0.0f) || (static_cast<float>(dr * dr + dc * dc) <= jumpRangeCellsSq);
	}
};

} // namespace mc2_move
