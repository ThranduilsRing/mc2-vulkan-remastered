#pragma once

#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <vector>

namespace mc2 {

// Presentation cache only. The script owns the route and republishes it on
// each mission tick, including the first tick after a save is restored.
struct FieldGuide {
	struct Point {
		float x{}, y{};
		int number{};
		bool visible{};
		std::string label;
	};
	static constexpr int capacity = 32;
	std::vector<Point> points;
	int selected = 0, target = 0;

	void setPoint(int slot, float x, float y, int number, bool visible, std::span<const char> label) {
		if (slot < 1 || slot > capacity || !std::isfinite(x) || !std::isfinite(y)) return;
		if (points.size() < static_cast<size_t>(slot)) points.resize(slot);
		auto& p = points[slot - 1];
		p.x = x;
		p.y = y;
		p.number = number;
		p.visible = visible;
		const auto text = label.first(std::min<size_t>(label.size(), 39));
		if (text.empty()) p.label.clear();
		else p.label.assign(text.begin(), std::ranges::find(text, '\0'));
	}

	void focus(int slot, int part) {
		selected = slot > 0 && slot <= capacity ? slot : 0;
		target = part > 0 ? part : 0;
	}
};

} // namespace mc2
