#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <vector>

namespace mc2 {

// Mission and unit scripts share the route and squad modes. An optional FIT
// block leaves the positional ABL variable layout of older imports intact.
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
	std::array<int, 64> modes{};
	bool legacy = false;

	bool revealed(int slot) const {
		// Before route state was saved, the script query always returned true.
		return legacy || (slot > 0 && slot <= std::ssize(points) && points[slot - 1].visible);
	}

	void setPoint(int slot, float x, float y, int number, bool visible, std::span<const char> label) {
		if (slot < 1 || slot > capacity || !std::isfinite(x) || !std::isfinite(y)) return;
		if (points.size() < static_cast<size_t>(slot)) points.resize(slot);
		auto& p = points[slot - 1];
		p.x = x;
		p.y = y;
		// Radar assignment and reveal can arrive in either order.
		if (number >= 0) p.number = number;
		p.visible |= visible;
		const auto text = label.first(std::min<size_t>(label.size(), 39));
		if (text.empty()) p.label.clear();
		else p.label.assign(text.begin(), std::ranges::find(text, '\0'));
	}

	void focus(int slot, int part) {
		if (slot >= 0) selected = slot > 0 && slot <= capacity ? slot : 0;
		target = part > 0 ? part : 0;
	}
	void save(auto& file) const {
		file.writeBlock("FieldGuide");
		file.writeIdLong("Selected", selected);
		file.writeIdLong("Target", target);
		file.writeIdLong("Legacy", legacy);
		for (int i = 0; i < std::ssize(modes); ++i)
			if (modes[i]) file.writeIdLong(("Mode" + std::to_string(i)).c_str(), modes[i]);
		for (int i = 0; i < std::ssize(points); ++i) {
			const auto& p = points[i];
			if (!p.visible && !p.number) continue;
			const auto key = "Point" + std::to_string(i);
			file.writeIdLong((key + "Number").c_str(), p.number);
			file.writeIdLong((key + "Visible").c_str(), p.visible);
			file.writeIdFloat(key + "X", p.x);
			file.writeIdFloat(key + "Y", p.y);
			auto label = p.label;
			std::ranges::replace_if(label, [](unsigned char c) { return c < 32 || c == '"' || c == '['; }, ' ');
			file.writeIdString((key + "Label").c_str(), label.c_str());
		}
	}

	void load(auto& file) {
		*this = {};
		if (file.seekBlock("FieldGuide") != 0) {
			legacy = true;
			return;
		}
		const auto read = [&](const std::string& key) {
			long n = 0;
			return file.readIdLong(key.c_str(), n) == 0 ? static_cast<int>(n) : 0;
		};
		legacy = read("Legacy") != 0;
		focus(read("Selected"), read("Target"));
		for (int i = 0; i < std::ssize(modes); ++i)
			modes[i] = read("Mode" + std::to_string(i));
		for (int i = 0; i < capacity; ++i) {
			const auto key = "Point" + std::to_string(i);
			float x{}, y{};
			if (file.readIdFloat(key + "X", x) || file.readIdFloat(key + "Y", y)) continue;
			char label[40]{};
			file.readIdString((key + "Label").c_str(), label, sizeof label);
			setPoint(i + 1, x, y, read(key + "Number"), read(key + "Visible") != 0, label);
		}
	}
};

} // namespace mc2
