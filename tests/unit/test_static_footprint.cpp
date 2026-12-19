// Trigger paths: code/static_footprint.h, code/collsn.cpp.
#include "doctest.h"
#include <cmath>
#include <vector>

#if __has_include("static_footprint.h")
#include "static_footprint.h"
#else
// RED-on-base adapter: the old implementation uses a pivot circle and scans only
// the own block. Copying this test to base must fail assertions, not compilation.
namespace mc2::collision {
struct Footprint2 {
 float ax = 0, ay = 0, bx = 0, by = 0, halfWidth = 0;
 float pivotX = 0, pivotY = 0, extent = 0;
 bool segment = false;
};
inline Footprint2 footprintFromPoints(const float*, int, float x, float y, float r) {
 Footprint2 f; f.pivotX = x; f.pivotY = y; f.extent = r; return f;
}
inline bool moverTouches(const Footprint2& f, float x, float y, float r) {
 const float dx = f.pivotX - x, dy = f.pivotY - y;
 float maxDist = f.extent + r; maxDist *= maxDist;
 return dx * dx + dy * dy < maxDist;
}
inline std::vector<int> blocksToScan(int, int, float, float, float, int, float) { return {}; }
}
#endif
using namespace mc2::collision;

namespace {
// Synthetic stock fence: 0.36 x 43.3 wu, pivot at one end, rotated by yaw (radians) about the pivot at (px,py).
std::vector<float> fencePoints(float px, float py, float yaw) {
	std::vector<float> xy;
	const float c = std::cos(yaw), s = std::sin(yaw);
	for (float z : {0.0f, 10.8f, 21.6f, 32.4f, 43.3f})
		for (float x : {-0.18f, 0.18f}) {
			xy.push_back(px + x * c - z * s);
			xy.push_back(py + x * s + z * c);
		}
	return xy;
}
}

TEST_CASE("footprintFromPoints: fence becomes a segment at any yaw") {
	for (float yawDeg : {0.0f, 90.0f, 45.0f, -30.0f}) {
		const float yaw = yawDeg * 3.14159265f / 180.0f;
		const auto xy = fencePoints(100.0f, -50.0f, yaw);
		const Footprint2 f = footprintFromPoints(xy.data(), static_cast<int>(xy.size() / 2), 100.0f, -50.0f, 20.0f);
		REQUIRE(f.segment);
		const float ex = 100.0f - 43.3f * std::sin(yaw), ey = -50.0f + 43.3f * std::cos(yaw);
		const float dPivotA = std::hypot(f.ax - 100.0f, f.ay + 50.0f), dPivotB = std::hypot(f.bx - 100.0f, f.by + 50.0f);
		const float nearEnd = dPivotA < dPivotB ? dPivotA : dPivotB;
		CHECK(nearEnd < 0.5f);
		const float fx = dPivotA < dPivotB ? f.bx : f.ax, fy = dPivotA < dPivotB ? f.by : f.ay;
		CHECK(std::hypot(fx - ex, fy - ey) < 0.5f);
		CHECK(f.halfWidth < 0.5f);
	}
}

TEST_CASE("footprintFromPoints: a square hut stays the authored circle") {
	const float xy[] = {-30, -30, 30, -30, 30, 30, -30, 30};
	const Footprint2 f = footprintFromPoints(xy, 4, 5.0f, 6.0f, 40.0f);
	CHECK_FALSE(f.segment);
	CHECK(f.extent == 40.0f);
	CHECK(f.pivotX == 5.0f);
}

TEST_CASE("moverTouches: far end of a fence hits, beside the middle does not") {
	const auto xy = fencePoints(0.0f, 0.0f, 0.0f);
	const Footprint2 f = footprintFromPoints(xy.data(), static_cast<int>(xy.size() / 2), 0.0f, 0.0f, 20.0f);
	CHECK(f.segment);
	CHECK(moverTouches(f, 0.0f, 40.0f, 5.0f));       // far end: the legacy pivot circle missed this
	CHECK(moverTouches(f, 3.0f, 21.0f, 5.0f));       // middle, crossing
	CHECK_FALSE(moverTouches(f, 20.0f, 21.0f, 5.0f)); // 20 wu beside the middle
	CHECK_FALSE(moverTouches(f, 0.0f, 60.0f, 5.0f));  // past the end
}

TEST_CASE("moverTouches: circle case equals the legacy expression exactly") {
	Footprint2 f;
	f.pivotX = 12.5f; f.pivotY = -7.25f; f.extent = 20.0f;
	unsigned seed = 12345u;
	auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (static_cast<float>(seed >> 8) / 16777216.0f) * 120.0f - 60.0f; };
	for (int i = 0; i < 1000; ++i) {
		const float px = rnd(), py = rnd(), r = 3.0f + (rnd() + 60.0f) * 0.1f;
		const float dx = f.pivotX - px, dy = f.pivotY - py;
		float maxDist = f.extent + r;
		maxDist *= maxDist;
		CHECK(moverTouches(f, px, py, r) == (dx * dx + dy * dy < maxDist));
	}
}

TEST_CASE("blocksToScan: near a line one neighbour, corner three, mid-block none, stable order") {
	const float side = 2560.0f;
	CHECK(blocksToScan(2, 2, 1280, 1280, side, 8, 150).empty());
	const auto one = blocksToScan(2, 2, 5.0f, 1280, side, 8, 150);
	REQUIRE(one.size() == 1);
	CHECK(one[0] == 2 * 8 + 1);
	const auto corner = blocksToScan(2, 2, 5.0f, 5.0f, side, 8, 150);
	REQUIRE(corner.size() == 3);
	CHECK(corner[0] == 1 * 8 + 1);
	CHECK(corner[1] == 1 * 8 + 2);
	CHECK(corner[2] == 2 * 8 + 1);
	CHECK(blocksToScan(0, 0, 5.0f, 5.0f, side, 8, 150).empty());   // map edge: nothing outside
}

TEST_CASE("footprintFromPoints: authored circle size does not hide a thin fence") {
 const auto xy = fencePoints(0, 0, 0);
 const auto f = footprintFromPoints(xy.data(), static_cast<int>(xy.size() / 2), 0, 0, 80);
 CHECK(f.segment);
 CHECK_FALSE(moverTouches(f, 20, 21, 5));
}

TEST_CASE("blocksToScan: exact reach includes the touching neighbour") {
 const auto blocks = blocksToScan(2, 2, 150, 1280, 2560, 8, 150);
 REQUIRE(blocks.size() == 1);
 CHECK(blocks[0] == 17);
}
