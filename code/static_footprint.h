// Static-collision footprint of long thin terrain objects (fences): pure predicates, no engine types.
// Trigger paths: code/static_footprint.h, code/carnage.cpp, code/collsn.cpp, code/terrobj.cpp.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace mc2::collision {

// A circle at the pivot (segment == false) is exactly the legacy extent test; a segment covers a long thin object whose pivot
// sits at one end.
struct Footprint2 {
	float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
	float halfWidth = 0.0f;
	float pivotX = 0.0f, pivotY = 0.0f, extent = 0.0f;
	bool segment = false;
};

// xy: n world-space (x,y) pairs of the stock collision shape. Segment only when the two farthest points are at least 4x the
// widest perpendicular offset apart (and 2x the authored extent); otherwise the legacy circle.
inline Footprint2 footprintFromPoints(std::span<const float> xy, float pivotX, float pivotY, float extent) {
	Footprint2 f;
	f.pivotX = pivotX; f.pivotY = pivotY; f.extent = extent;
	f.ax = f.bx = pivotX; f.ay = f.by = pivotY;
	const int n = static_cast<int>(xy.size() / 2);
	if (n < 2) return f;
	// Farthest pair, O(n^2): cover lists are tiny (<= a few hundred points).
	int ia = 0, ib = 1;
	float best = -1.0f;
	for (int i = 0; i < n; ++i)
		for (int j = i + 1; j < n; ++j) {
			const float dx = xy[2 * j] - xy[2 * i], dy = xy[2 * j + 1] - xy[2 * i + 1];
			const float d = dx * dx + dy * dy;
			const bool farther = d > best;
			ia = farther ? i : ia;
			ib = farther ? j : ib;
			best = std::fmax(best, d);
		}
	const float len = std::sqrt(best);
	if (len <= 0.0f) return f;
	const float ax = xy[2 * ia], ay = xy[2 * ia + 1], bx = xy[2 * ib], by = xy[2 * ib + 1];
	const float ux = (bx - ax) / len, uy = (by - ay) / len;
	float w = 0.0f;
	for (int i = 0; i < n; ++i) {
		const float px = xy[2 * i] - ax, py = xy[2 * i + 1] - ay;
		w = std::fmax(w, std::fabs(px * uy - py * ux));
	}
	if (len < 4.0f * w || len < 2.0f * extent) return f;
	f.ax = ax; f.ay = ay; f.bx = bx; f.by = by; f.halfWidth = w; f.segment = true;
	return f;
}

// Does a mover circle at (px,py) with radius moverR touch the footprint? obj2 is the static object.
inline bool moverTouches(const Footprint2& f, float px, float py, float moverR) {
	if (!f.segment) {
		const float dx = f.pivotX - px, dy = f.pivotY - py;
		float maxDist = f.extent + moverR;
		maxDist *= maxDist;
		return dx * dx + dy * dy < maxDist;
	}
	const float abx = f.bx - f.ax, aby = f.by - f.ay;
	const float l2 = abx * abx + aby * aby;
	float t = l2 > 0.0f ? ((px - f.ax) * abx + (py - f.ay) * aby) / l2 : 0.0f;
	t = std::clamp(t, 0.0f, 1.0f);
	const float cx = f.ax + t * abx - px, cy = f.ay + t * aby - py;
	const float r = moverR + f.halfWidth;
	return cx * cx + cy * cy <= r * r;
}

// Own block of a world point, matching GameObject::getBlockAndVertexNumber: vertex column = (trunc(x) >> 7) + half,
// vertex row = half - ((trunc(y) >> 7) + 1) (rows grow as y falls). offX is the distance from the block's low-x edge,
// offY the distance from its high-y edge (the edge towards row - 1), both in world units.
struct BlockPos { int col = 0, row = 0; float offX = 0.0f, offY = 0.0f; };
inline BlockPos blockOfPoint(float x, float y, float wuPerVertex, int halfVerticesMapSide, int verticesBlockSide) {
	BlockPos b;
	// Engine order: truncate the coordinate to an int, then shift by 7 (wuPerVertex is asserted 128). Not floor(): at -0.5 the engine's column is 0.
	const int vx = (static_cast<int>(x) >> 7) + halfVerticesMapSide;
	const int vy = halfVerticesMapSide - ((static_cast<int>(y) >> 7) + 1);
	b.col = vx / verticesBlockSide;
	b.row = vy / verticesBlockSide;
	b.offX = x - static_cast<float>(b.col * verticesBlockSide - halfVerticesMapSide) * wuPerVertex;
	b.offY = static_cast<float>(halfVerticesMapSide - b.row * verticesBlockSide) * wuPerVertex - y;
	return b;
}

// Neighbour terrain blocks (ascending id, no duplicates, never the own block) a mover circle at (px,py) can reach segment
// footprints in. blockSide = world units per block edge, blocksPerRow = blocks along the map edge, reach = moverR + the
// longest segment. Block id = row * blocksPerRow + col, with col from x and row from -y is the engine's business: the caller
// passes the already-derived own col/row and the in-block offsets measured from the block's col/row-low edge.
inline std::vector<int32_t> blocksToScan(int ownCol, int ownRow, float offX, float offY, float blockSide, int blocksPerRow,
                                         float reach) {
	std::vector<int32_t> out;
	const int dxLo = offX < reach ? -1 : 0, dxHi = (blockSide - offX) < reach ? 1 : 0;
	const int dyLo = offY < reach ? -1 : 0, dyHi = (blockSide - offY) < reach ? 1 : 0;
	for (int dy = dyLo; dy <= dyHi; ++dy)
		for (int dx = dxLo; dx <= dxHi; ++dx) {
			if (!dx && !dy) continue;
			const int c = ownCol + dx, r = ownRow + dy;
			if (c < 0 || r < 0 || c >= blocksPerRow || r >= blocksPerRow) continue;
			out.push_back(r * blocksPerRow + c);
		}
	return out;
}

// The block numbers that exist among `block` and the eight around it, ascending. The left and right map edge is NOT checked:
// from the first or last column the numbers run on into the neighbouring row. The splash pass depends on that order and reach.
struct NearbyBlocks {
	std::array<int, 9> numbers{};
	std::size_t count = 0;
	const int* begin() const { return numbers.data(); }
	const int* end() const { return numbers.data() + count; }
};

inline NearbyBlocks blocksAround(int block, int blocksPerRow) {
	NearbyBlocks out;
	for (int rowStep = -1; rowStep <= 1; ++rowStep)
		for (int colStep = -1; colStep <= 1; ++colStep) {
			const int number = block + rowStep * blocksPerRow + colStep;
			if (number >= 0 && number < blocksPerRow * blocksPerRow) out.numbers[out.count++] = number;
		}
	return out;
}

} // namespace mc2::collision
