#pragma once

#include <vector>

namespace script_reveal {

// MC1 alarm SetRevealed uses radius 10: that is a local reveal, not a sensor probe.
inline constexpr float kAlarmRadius = 10.0f;

struct Cell {
	int row = 0;
	int col = 0;
};

// One sensor probe per map cell and mission. The scenario clock going backwards starts a new mission.
class ProbeCells {
public:
	[[nodiscard]] bool wantsProbe(float radius) const { return radius > kAlarmRadius; }
	void observeTime(float now) {
		if (now < lastTime_)
			cells_.clear();
		lastTime_ = now;
	}
	[[nodiscard]] bool claim(int row, int col) {
		for (const Cell& cell : cells_) {
			if (cell.row == row && cell.col == col)
				return false;
		}
		cells_.push_back(Cell{row, col});
		return true;
	}
	void clear() { cells_.clear(); }

private:
	std::vector<Cell> cells_;
	float lastTime_ = 0.0f;
};

}  // namespace script_reveal
