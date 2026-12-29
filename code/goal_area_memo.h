#pragma once
#include <cstddef>
#include <vector>

namespace mc2 {
// Reachability from one area, remembered for ONE goal calculation only. Positive and negative answers are both
// kept, whether or not the map has a path-exists table, and nothing is carried to the next calculation: the answer
// depends on the mover's team and on gates that change owner or lock state between calculations.
class GoalAreaMemo {
	std::vector<unsigned char> values;
	long from;
public:
	GoalAreaMemo(long fromArea, long numAreas) : values(numAreas > 0 ? static_cast<std::size_t>(numAreas) : 0, 0), from(fromArea) {}
	// 0 = not known yet (GLOBALPATH_EXISTS_UNKNOWN), 1 = exists, 2 = does not exist.
	unsigned char get(long area) const {
		return (area >= 0 && static_cast<std::size_t>(area) < values.size()) ? values[static_cast<std::size_t>(area)] : 0;
	}
	void set(long fromArea, long toArea, unsigned char value) {
		if (fromArea == from && toArea >= 0 && static_cast<std::size_t>(toArea) < values.size())
			values[static_cast<std::size_t>(toArea)] = value;
	}
};
}
