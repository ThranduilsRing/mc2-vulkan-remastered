// tests/unit/test_gui_bridge.cpp
//
// Widget text accepts literals, owned strings and views alongside resource IDs.

#include "doctest.h"

#include "aedit.h"
#include "alistbox.h"
#include "asystem.h"

#include <algorithm>
#include <concepts>
#include <string>
#include <string_view>

namespace
{
template <class W> concept TakesLiteral = requires(W& w) { w.setText("x"); };
template <class W> concept TakesStdString = requires(W& w, const std::string& s) { w.setText(s); };
template <class W> concept TakesStringView = requires(W& w, std::string_view e) { w.setText(e); };
template <class W> concept TakesResourceId = requires(W& w) { w.setText(0L); };
template <class W> concept TakesCString = requires(W& w, const char* p) { w.setText(p); };

template <class E> concept EditTakesLiteral = requires(E& e) { e.setEntry("x"); };
template <class E> concept EditTakesStdString = requires(E& e, const std::string& s) { e.setEntry(s, 1); };
template <class E> concept EditTakesStringView = requires(E& e, std::string_view s) { e.setEntry(s); };
template <class E> concept EditReturnsStdString = requires(const E& e) { { e.entry() } -> std::same_as<std::string>; };

static_assert(TakesLiteral<aText> && TakesStdString<aText> && TakesStringView<aText> && TakesResourceId<aText> && TakesCString<aText>);
static_assert(TakesLiteral<aTextListItem> && TakesStdString<aTextListItem> && TakesStringView<aTextListItem> && TakesResourceId<aTextListItem> && TakesCString<aTextListItem>);
static_assert(EditTakesLiteral<aEdit> && EditTakesStdString<aEdit> && EditTakesStringView<aEdit> && EditReturnsStdString<aEdit>);
} // namespace

TEST_CASE("widget text: every caller shape resolves to one overload")
{
	CHECK(TakesLiteral<aText>);                // asserted at compile time above; this case keeps the file in the doctest report
}

// The harness does not link gui/*.cpp, so the null path cannot run here. The
// const char* overloads are inline wrappers (nullptr -> empty view); what can
// be pinned is that they stay distinct from the string_view and resource-id
// overloads for a null pointer argument.
namespace
{
template <class W> concept TakesNullCString = requires(W& w, const char* p) { w.setText(p); };
template <class E> concept EditTakesNullCString = requires(E& e, const char* p) { e.setEntry(p); e.setEntry(p, 1); };
static_assert(TakesNullCString<aText> && TakesNullCString<aTextListItem> && EditTakesNullCString<aEdit>);
}

TEST_CASE("widget text: const char* overload exists for null-safe forwarding")
{
	CHECK(TakesNullCString<aText>);
}

TEST_CASE("edit text input focus: counts focused fields until the last loses it")
{
	int focused = 0;
	focused = mc2::gui::editTextInputFocusNext(focused, true);
	CHECK(focused == 1);
	focused = mc2::gui::editTextInputFocusNext(focused, true);
	CHECK(focused == 2);
	CHECK(mc2::gui::editTextInputFocusNext(focused, false) == 1);
	CHECK(mc2::gui::editTextInputFocusNext(1, false) == 0);
	CHECK(mc2::gui::editTextInputFocusNext(0, false) == 0);
}

TEST_CASE("edit text input focus: a focused field destroyed releases its hold")
{
	{
		mc2::gui::EditTextInputFocus field;
		CHECK_FALSE(field.set(true));
		CHECK(mc2::gui::editTextInputFocusCount() == 1);
	}
	CHECK(mc2::gui::editTextInputFocusCount() == 0);
}

#include "ui_map_line.h"
#include "../../code/pilot_drag_rule.h"
#include <vector>

TEST_CASE("ui map line: a pixel rectangle prints its centre on the 800x600 script grid")
{
	const mc2::uimap::Item items[] = {{"button", 7, 800, 600, 100, 40, true, true, "HIRE PILOTS"}, {"button", 8, 0, 0, 160, 120, false, true, ""}};
	const std::string out = mc2::uimap::line("mech_bay", items, 1600, 1200);
	CHECK(out.find("screen=mech_bay kind=button id=7 x=425 y=310 ") != std::string::npos);
	CHECK(out.find("text=HIRE_PILOTS\n") != std::string::npos);
	CHECK(out.find("id=8 x=40 y=30 w=80 h=60 enabled=0 showing=1") != std::string::npos);
	CHECK(out.ends_with("[UI_MAP v1] screen=mech_bay items=2\n"));
	CHECK(std::count(out.begin(), out.end(), '\n') == 3);
}

TEST_CASE("ui map line: a screen with no items says why")
{
	CHECK(mc2::uimap::line("load", {}, 800, 600, "legacy_loading") == "[UI_MAP v1] screen=load items=0 reason=legacy_loading\n");
}

TEST_CASE("ui map: a button whose centre lies on the open hire panel is not listed as clickable")
{
	// Canvas rectangles: REMOVE PILOT under the panel, ADD PILOT above it, MAIN MENU beside it.
	const auto item = [](long id, float x, float y, float w, float h) { return mc2::uimap::Item{"button", id, x / 800.f, y / 600.f, w / 800.f, h / 600.f, true, true, {}}; };
	const auto panelTakes = [](bool open) { return [open](float x, float y) { return mc2::onOpenPanel(open, x, y, 154.f, 88.f, 492.f, 230.f); }; };
	std::vector<mc2::uimap::Item> items{item(1, 356, 104, 176, 42), item(2, 356, 58, 176, 42), item(3, 678, 60, 100, 20)};
	auto open = items;
	mc2::uimap::dropTaken(open, panelTakes(true));
	REQUIRE(open.size() == 2);
	CHECK(open[0].id == 2);
	CHECK(open[1].id == 3);
	mc2::uimap::dropTaken(items, panelTakes(false));
	CHECK(items.size() == 3);
}

TEST_CASE("ui map line: a screen whose own update was skipped is not listed as clickable")
{
	CHECK(mc2::uimap::emptyReason(false) == "screen_update_skipped");
	CHECK(mc2::uimap::emptyReason(true) == "no_buttons_reachable");
}
