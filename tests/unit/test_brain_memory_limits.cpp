// HUNT-046-P0: brain memory cell bound shared by the runtime and the editor validators.
#include "doctest.h"

#include "brain_memory_limits.h"

TEST_SUITE("BrainMemoryLimits")
{

TEST_CASE("cell limit is the 60-cell runtime array")
{
	static_assert(NUM_MEMORY_CELLS == 60);
	CHECK(isValidBrainMemoryCell(0));
	CHECK(isValidBrainMemoryCell(59));
	CHECK_FALSE(isValidBrainMemoryCell(60));
	CHECK_FALSE(isValidBrainMemoryCell(1023));
	CHECK_FALSE(isValidBrainMemoryCell(1024));
	CHECK_FALSE(isValidBrainMemoryCell(-1));
	CHECK_FALSE(isValidBrainMemoryCell(0x7fffffffLL));
}

}
