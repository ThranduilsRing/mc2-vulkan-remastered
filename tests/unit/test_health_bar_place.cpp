// The health bar must follow its unit's rectangle smoothly: a floor() on the left edge made it tremble a pixel against the brackets.
#include "doctest.h"
#include "health_bar_place.h"
#include <cmath>

TEST_CASE("health_bar_place: the bar stays centred on the rectangle while it moves in sub-pixel steps") {
	const float width = 40.f, height = 4.f, offset = 8.f;
	for (int step = 0; step <= 30; ++step) {
		const float shift = step * 0.1f;
		const float left = 100.f + shift, right = 137.f + shift;
		const HealthBarPlace p = healthBarPlace(left, 50.f, right, width, height, offset);
		const float middle = (left + right) / 2.f;
		CHECK(std::fabs((middle - p.leftX) - width / 2) < 0.001f);
		CHECK(p.topY == doctest::Approx(50.f - offset - height));
	}
}
