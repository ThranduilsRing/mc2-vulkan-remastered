#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "save_archive.h"

namespace script_reveal {

// MC1 alarm SetRevealed uses radius 10: that is a local reveal, not a sensor probe.
inline constexpr float kAlarmRadius = 10.0f;

struct Cell {
	int row = 0;
	int col = 0;
};

// One sensor probe per map cell and mission. Mission::init and Mission::destroy clear it at every mission boundary.
class ProbeCells {
public:
	[[nodiscard]] bool wantsProbe(float radius) const { return radius > kAlarmRadius; }
	[[nodiscard]] bool claim(int row, int col) {
		for (const Cell& cell : cells_) {
			if (cell.row == row && cell.col == col)
				return false;
		}
		cells_.push_back(Cell{row, col});
		return true;
	}
	void clear() { cells_.clear(); }

	// PRBC v1: count, then (row, col) per claimed cell. Empty when nothing is claimed. Saved so a loaded game does not probe a cell again.
	static constexpr std::uint32_t kSectionVersion = 1;
	[[nodiscard]] mc2::save::Bytes saveSection() const {
		if (cells_.empty())
			return {};
		mc2::save::Archive a;
		auto n = static_cast<std::uint32_t>(cells_.size());
		a(n);
		for (const Cell& cell : cells_) {
			auto row = static_cast<std::int32_t>(cell.row);
			auto col = static_cast<std::int32_t>(cell.col);
			a(row);
			a(col);
		}
		return a.good() ? a.bytes() : mc2::save::Bytes{};
	}
	// False leaves the list untouched (parsed into staging first).
	[[nodiscard]] bool restoreSection(std::span<const std::uint8_t> payload) {
		mc2::save::Archive a(payload);
		std::uint32_t n = 0;
		a(n);
		if (a.good() && n > kMaxSavedCells)
			a.reject("probe_cell_count");
		std::vector<Cell> staged;
		for (std::uint32_t k = 0; a.good() && k < n; ++k) {
			std::int32_t row = 0, col = 0;
			a(row);
			a(col);
			if (a.good())
				staged.push_back(Cell{row, col});
		}
		if (!a.finish())
			return false;
		cells_ = std::move(staged);
		return true;
	}

private:
	static constexpr std::uint32_t kMaxSavedCells = 1u << 20;
	std::vector<Cell> cells_;
};

inline ProbeCells& missionProbeCells() {
	static ProbeCells cells;
	return cells;
}

inline void beginMission() { missionProbeCells().clear(); }

}  // namespace script_reveal
