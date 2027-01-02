#include "doctest.h"
#include "static_box_rect.h"

namespace {
// Camera at the origin looking down +z: w = z, screen = 100 * x / z.
void project(const glm::vec3& p, float& x, float& y, float& w)
{
	w = p.z;
	x = w > 1e-4f ? 100.0f * p.x / w : 0.0f;
	y = w > 1e-4f ? 100.0f * p.y / w : 0.0f;
}
void noRotate(glm::vec3&, float) {}
}

TEST_CASE("static box overlay rect: a box in front of the camera gives a sane rectangle")
{
	mc2::StaticBoxRect r;
	REQUIRE(mc2::projectStaticBoxRect({0, 0, 10}, 0.0f, {-1, -1, -1}, {1, 1, 1}, noRotate, project, r));
	CHECK(r.behind == 0);
	CHECK(r.minX < 0.0f);
	CHECK(r.maxX > 0.0f);
	CHECK(r.minY < r.maxY);
	CHECK(r.maxX - r.minX < 100.0f);
}

TEST_CASE("static box overlay rect: a corner behind the camera gives no rectangle")
{
	mc2::StaticBoxRect r;
	CHECK_FALSE(mc2::projectStaticBoxRect({0, 0, 0.5f}, 0.0f, {-1, -1, -1}, {1, 1, 1}, noRotate, project, r));
	CHECK(r.behind > 0);
}
