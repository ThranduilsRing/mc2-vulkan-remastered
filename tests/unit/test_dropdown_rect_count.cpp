// tests/unit/test_dropdown_rect_count.cpp
//
// Drop list / combo box Rectcount (from a FIT file) is clamped before it sizes rects[].

#include "doctest.h"

#include "../../gui/rect_count_clamp.h"

TEST_CASE("dropdown Rectcount: stock values pass through")
{
	for (long n : {3L, 4L, 5L})
	{
		CHECK(clampDropdownRectCount(n) == n);
		CHECK(dropdownRectAllocCount(clampDropdownRectCount(n)) == n);
	}
}

TEST_CASE("dropdown Rectcount: malformed values still leave rects[2] addressable")
{
	for (long n : {-5L, 0L, 1L, 2L})
		CHECK(dropdownRectAllocCount(clampDropdownRectCount(n)) >= 3);
	CHECK(clampDropdownRectCount(-5) == 0);
}

TEST_CASE("dropdown Rectcount: huge values stay under MAX_CHILDREN with the other children")
{
	CHECK(clampDropdownRectCount(100) == DROPDOWN_MAX_RECTS);
	CHECK(clampDropdownRectCount(0x7fffffffL) + 4 <= 64);
}
