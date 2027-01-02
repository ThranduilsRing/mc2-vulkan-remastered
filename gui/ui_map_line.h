// The hit regions of a front-end screen as log lines, so the scripted mouse (MC2_INPUT_SCRIPT) can find a button.
// Pure: no engine types. Rectangles come in pixels of a width x height display and leave on the script's 800x600 grid.
#pragma once

#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::uimap {

struct Item {
	std::string kind;
	long id = 0;
	float x = 0, y = 0, w = 0, h = 0;
	bool enabled = true, showing = true;
	std::string text;
};

constexpr float kGridWidth = 800.0f, kGridHeight = 600.0f;

// Why a screen lists nothing: its own update did not run this frame (a dialog or panel holds the pointer, or a one-frame
// early return), else no button was found.
inline std::string_view emptyReason(bool screenUpdated)
{
	return screenUpdated ? "no_buttons_reachable" : "screen_update_skipped";
}

// Drops every item whose centre a panel over the screen takes the click from. `taken` gets the centre on the 800x600 grid.
template <class Taken>
void dropTaken(std::vector<Item>& items, Taken taken)
{
	std::erase_if(items, [&](const Item& item) { return taken((item.x + item.w * 0.5f) * kGridWidth, (item.y + item.h * 0.5f) * kGridHeight); });
}

inline std::string line(std::string_view screen, std::span<const Item> items, float width, float height, std::string_view reason = {})
{
	std::string out;
	if (width <= 0 || height <= 0)
		return out;
	for (const Item& item : items) {
		std::string text = item.text;
		for (char& c : text)
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
				c = '_';
		out += std::format("[UI_MAP v1] screen={} kind={} id={} x={:.0f} y={:.0f} w={:.0f} h={:.0f} enabled={} showing={} text={}\n",
			screen, item.kind, item.id,
			(item.x + item.w * 0.5f) * kGridWidth / width, (item.y + item.h * 0.5f) * kGridHeight / height,
			item.w * kGridWidth / width, item.h * kGridHeight / height,
			item.enabled ? 1 : 0, item.showing ? 1 : 0, text);
	}
	out += std::format("[UI_MAP v1] screen={} items={}", screen, items.size());
	if (!reason.empty())
		out += std::format(" reason={}", reason);
	out += '\n';
	return out;
}

} // namespace mc2::uimap
