#pragma once
// Row of the [5][2] TargetMoveModifierTable for a speed: first row whose limit >= speed, clamped to the last row
// (a modded table without a catch-all final row must not index past the end).
inline int targetMoveModifierRow(const long (&table)[5][2], float speed)
{
	int i = 0;
	for (; i < 5; i++)
		if (speed <= static_cast<float>(table[i][0]))
			break;
	return i > 4 ? 4 : i;
}
