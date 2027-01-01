#include "doctest.h"
#include "render_submissions.h"

// The game defines these in mclib/render_submission_diag.cpp, which needs the profiler.
bool g_txmmgrBoundsTrace = false;
std::atomic<unsigned long long> g_txmmgr_vertex_block_exhausted{0};
std::atomic<unsigned long long> g_txmmgr_add_vertices_overflow_prevented{0};

TEST_CASE("vertex pool: memory follows what a frame draws, not the capacity")
{
	gos_VERTEXManager pool;
	pool.init(32000000);
	CHECK(pool.storageBytes() == 0);
	gos_VERTEX* const first = pool.getVertexBlock(60000);
	REQUIRE(first);
	first[59999].x = 7.0f;
	gos_VERTEX* const second = pool.getVertexBlock(60000);   // does not fit behind the first: a new chunk, the first stays where it is
	gos_VERTEX* const large = pool.getVertexBlock(200000);   // larger than a chunk: still one block in a row
	REQUIRE(second);
	REQUIRE(large);
	second[0].x = large[0].x = large[199999].x = 1.0f;
	CHECK(first[59999].x == 7.0f);
	const size_t held = pool.storageBytes();
	CHECK(held < 16u << 20);
	pool.reset();   // the next frame takes the same memory again
	CHECK(pool.getVertexBlock(60000) == first);
	CHECK(pool.getVertexBlock(60000) == second);
	CHECK(pool.getVertexBlock(200000) == large);
	CHECK(pool.storageBytes() == held);
}

TEST_CASE("vertex pool: the capacity is still the limit")
{
	gos_VERTEXManager pool;
	CHECK(pool.getVertexBlock(1) == nullptr);
	pool.init(100);
	CHECK(pool.getVertexBlock(-1) == nullptr);
	CHECK(pool.getVertexBlock(60) != nullptr);
	CHECK(pool.getVertexBlock(41) == nullptr);
	CHECK(pool.getVertexBlock(40) != nullptr);
	CHECK(pool.getVertexBlock(1) == nullptr);
}

TEST_CASE("vertex pool: a batch that grows a little each frame does not pile up chunks")
{
	gos_VERTEXManager pool;
	pool.init(32000000);
	for (long frame = 0; frame < 500; ++frame) {
		REQUIRE(pool.getVertexBlock(65538 + 6 * frame));
		pool.reset();
	}
	CHECK(pool.storageBytes() < 16u << 20);
}
