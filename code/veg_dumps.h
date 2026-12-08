#pragma once
// Load-time vegetation instruments (log only; MC2_DIAG_TAGS=TREE_BOUNDS / TREE_LOS / VEG_REG). Each is a no-op when its tag is off.
void mc2EmitTreeBoundsDump(const char* stage);   // [TREE_BOUNDS v1] per tree + [TREE_LOS v1] summary
