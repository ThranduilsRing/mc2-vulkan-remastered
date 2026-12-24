#pragma once

// Counts wrapped lines. nextBreak(text, bytesLeft) says how many bytes the next line uses.
template <typename BreakFinder>
constexpr int countLinesWith(const char* text, int length, BreakFinder&& nextBreak)
{
	int lines = 0;
	int offset = 0;
	while (offset < length)
	{
		const int bytesLeft = length - offset;
		const int used = nextBreak(text + offset, bytesLeft);
		if (used <= 0)
			break;
		++lines;
		if (used >= bytesLeft)
			break;
		offset += used;
	}
	return lines;
}
