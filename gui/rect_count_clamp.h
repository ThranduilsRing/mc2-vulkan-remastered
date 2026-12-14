#ifndef RECT_COUNT_CLAMP_H
#define RECT_COUNT_CLAMP_H
// Rectcount comes from a FIT file and sizes the rects[] array of the drop list and combo box.
// The widgets index rects[0..2] unconditionally and add every rect as a child (MAX_CHILDREN = 64).
inline constexpr long DROPDOWN_MAX_RECTS = 60;
inline constexpr long DROPDOWN_MIN_RECTS = 3;

inline constexpr long clampDropdownRectCount( long fileCount )
{
	return fileCount < 0 ? 0 : (fileCount > DROPDOWN_MAX_RECTS ? DROPDOWN_MAX_RECTS : fileCount);
}

// Number of aRect slots to allocate for a clamped file count (rects[2] must always exist).
inline constexpr long dropdownRectAllocCount( long clampedCount )
{
	return clampedCount < DROPDOWN_MIN_RECTS ? DROPDOWN_MIN_RECTS : clampedCount;
}
#endif
