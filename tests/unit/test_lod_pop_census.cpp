// Trigger paths: mclib/lod_pop_census.h.
#include "lod_pop_census.h"
#include "doctest.h"

using namespace mc2::lodpop;

TEST_CASE("lod pop census: swaps inside 50 m count as near, every swap counts as all, per class") {
	Census c;
	c.note(Kind::Building, 10.0f);
	c.note(Kind::Building, 49.9f);
	c.note(Kind::Building, 50.0f);    // the radius is exclusive
	c.note(Kind::Tree, 120.0f);
	c.note(Kind::Mech, 0.0f);
	c.note(Kind::Mech, -1.0f);        // unknown distance: counted in all, never near
	const Window w = c.take();
	CHECK(w.closeToEye[0] == 2u); CHECK(w.all[0] == 3u);
	CHECK(w.closeToEye[1] == 0u); CHECK(w.all[1] == 1u);
	CHECK(w.closeToEye[2] == 1u); CHECK(w.all[2] == 2u);
}

TEST_CASE("lod pop census: take() resets the window") {
	Census c;
	c.note(Kind::Tree, 5.0f);
	CHECK(c.take().closeToEye[1] == 1u);
	const Window w = c.take();
	CHECK(w.closeToEye[1] == 0u);
	CHECK(w.all[1] == 0u);
}
