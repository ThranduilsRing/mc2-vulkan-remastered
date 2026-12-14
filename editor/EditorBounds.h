// EditorBounds.h -- header-only, std-only bounds kernels for the editor's bounded-copy fixes
// (EDITOR-PLAYTEST-1213 slice 2: 043-C1, 043-C2, 041-C5, 041-C4). Unit-tested without MFC in
// tests/unit/test_editor_bounds.cpp.
#pragma once

#include <cstddef>
#include <cstring>

namespace EditorBounds
{

// 043-C1: a catalog array of `cap` entries has room for one more entry iff count is in [0, cap).
inline bool HasRoom(long count, long cap)
{
	return count >= 0 && count < cap;
}

// 041-C5: number of names a getter may copy into a caller array of `capacity` entries.
inline int NamesToCopy(int capacity, size_t available)
{
	if (capacity <= 0)
		return 0;
	return available < (size_t)capacity ? (int)available : capacity;
}

// 041-C4: the tactical-map marker writes rows i+1..i+3 and columns j-1..j+3 of an S x S bitmap
// (S = side*3). It fits only when i+3 and j+3 are inside the bitmap and i,j are not on the
// first row/column (the marker starts at column j-1).
inline bool MarkerFits(long i, long j, long S)
{
	return i > 0 && j > 0 && i + 3 < S && j + 3 < S;
}

// 043-C2: bounded CSV field extraction. Copies the field at *pLine (terminated by ',', '\n' or
// NUL) into pBuf (capacity bufLen, always NUL-terminated, truncated when too long), advances
// *pLine to the next field, and never reads past the NUL that ends the line. Returns the copied
// length (0 for an empty or missing field). A missing column leaves *pLine on the NUL.
inline int ExtractField(const unsigned char*& pLine, char* pBuf, int bufLen)
{
	if (bufLen <= 0)
		return 0;
	int n = 0;
	while (pLine[n] != '\0' && pLine[n] != ',' && pLine[n] != '\n')
		++n;
	const int copy = n < bufLen - 1 ? n : bufLen - 1;
	memcpy(pBuf, pLine, (size_t)copy);
	pBuf[copy] = '\0';
	pLine += n;
	if (*pLine != '\0')
		++pLine;          // step over the delimiter, never over the terminating NUL
	return copy;
}

// 109: command-line tokenizer slot check (argv[] has `cap` entries).
inline bool ArgvHasRoom(int nArgs, int cap)
{
	return HasRoom(nArgs, cap);
}

// 109: bounded strcat. Appends src to the NUL-terminated dst (capacity cap) truncating at the
// end; returns the resulting length. dst stays NUL-terminated.
inline size_t AppendBounded(char* dst, size_t cap, const char* src)
{
	if (cap == 0)
		return 0;
	size_t len = strnlen(dst, cap - 1);
	while (*src && len + 1 < cap)
		dst[len++] = *src++;
	dst[len] = '\0';
	return len;
}

// 109: removes a trailing character (the closing quote) only when the string is not empty.
inline void ChopLast(char* s)
{
	const size_t n = strlen(s);
	if (n > 0)
		s[n - 1] = '\0';
}

// 109: a brain/cell count read from a mission file is usable only in [0, kMaxBrainCells].
constexpr long kMaxBrainCells = 65536;
inline bool BrainCellCountOk(long n)
{
	return n >= 0 && n <= kMaxBrainCells;
}

// 109: waypoint count read from a mission file is clamped so a bogus value cannot loop ~4e9 times.
constexpr unsigned long kMaxWaypoints = 4096;
inline unsigned long ClampWaypointCount(unsigned long n)
{
	return n < kMaxWaypoints ? n : kMaxWaypoints;
}

// 109: a cell is on the map when 0 <= row,col < (realVerticesMapSide-1)*3.
inline bool CellOnMap(long row, long col, long realVerticesMapSide)
{
	const long side = (realVerticesMapSide - 1) * 3;
	return row >= 0 && col >= 0 && row < side && col < side;
}

} // namespace EditorBounds
