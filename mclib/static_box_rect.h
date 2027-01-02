#pragma once
// Screen rectangle of a static object's designer box, shared by the pick test and the selection overlay
// (bars, brackets, name) so both read one projection.
#include <algorithm>
#include <glm/vec3.hpp>

namespace mc2 {

struct StaticBoxRect {
	float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
	int behind = 0;   // corners at or behind the near plane
};

// boxStart/boxEnd are the box corners in render coordinates. rotate(vec, angle) turns a corner about the object, project(point,
// x, y, w) gives its screen position and clip w. A box with any corner behind the near plane has no reliable rectangle
// (a near-clipped corner projects to (0,0) and stretches it over the view): false, and out.behind says how many.
template <class Rotate, class Project>
bool projectStaticBoxRect(const glm::vec3& position, float rotation, const glm::vec3& boxStart, const glm::vec3& boxEnd,
                          Rotate&& rotate, Project&& project, StaticBoxRect& out)
{
	out = {};
	for (int i = 0; i < 8; ++i) {
		glm::vec3 c((i & 1) ? boxEnd.x : boxStart.x, (i & 2) ? boxEnd.y : boxStart.y, (i & 4) ? boxEnd.z : boxStart.z);
		if (rotation != 0.0f)
			rotate(c, -rotation);
		const glm::vec3 p = position + c;
		float x = 0.0f, y = 0.0f, w = 0.0f;
		project(p, x, y, w);
		if (w <= 1e-4f)
			++out.behind;
		if (i == 0) {
			out.minX = out.maxX = x;
			out.minY = out.maxY = y;
		} else {
			out.minX = std::min(out.minX, x);
			out.maxX = std::max(out.maxX, x);
			out.minY = std::min(out.minY, y);
			out.maxY = std::max(out.maxY, y);
		}
	}
	return out.behind == 0;
}

}  // namespace mc2
