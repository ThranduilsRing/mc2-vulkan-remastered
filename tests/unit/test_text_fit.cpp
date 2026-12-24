// gosRenderer::drawText bounded-region fit math (GameOS/gameos/text_fit.h).
#include "doctest.h"
#include "text_fit.h"
#include "text_line_count.h"

using mc2::textfit::fitLines;

TEST_CASE("text fit: bounded line widths keep their original scale")
{
    CHECK(mc2::textfit::fitWidth(100, 80) == 1.f);
    CHECK(mc2::textfit::fitWidth(100, 100) == 1.f);
    CHECK(mc2::textfit::fitWidth(100, 0) == 1.f);
}

TEST_CASE("text fit: an overwide word fits its region and alignment")
{
    const float scale = mc2::textfit::fitWidth(100, 250);
    CHECK(scale == doctest::Approx(0.4f));
    CHECK(250 * scale == doctest::Approx(100.f));
    CHECK((100 - 250 * scale) / 2 == doctest::Approx(0.f));
    CHECK(mc2::textfit::fitWidth(0, 250) == 0.f);
}

TEST_CASE("text fit: six-digit support RP line stays inside the panel")
{
    // The 1024- and 1920-family layouts share these panel-local X coordinates.
    constexpr int panelLeft = 5, textLeft = 9, panelRight = 211, inset = 2;
    constexpr int compactRpWidth = 196;
    constexpr int wideRpWidth = 230;
    CHECK(mc2::textfit::fitWidth(panelRight - inset - textLeft, compactRpWidth) == 1.f);

    const struct { int width, height; } displays[] = {
        {1920, 1080}, {2560, 1440}, {3840, 2160}, {2000, 1084}, {3440, 1440},
    };
    for (const auto& display : displays) {
        CAPTURE(display.width);
        CAPTURE(display.height);
        const float canvasWidth = std::min(static_cast<float>(display.width), display.height * (16.f / 9.f));
        const float scale = canvasWidth / 1920.f;
        const float offset = (display.width - canvasWidth) / 2.f;
        const float fit = mc2::textfit::fitWidth(panelRight - inset - textLeft, wideRpWidth);
        CHECK(offset + textLeft * scale >= offset + panelLeft * scale);
        CHECK(offset + (textLeft + wideRpWidth * fit) * scale <= offset + panelRight * scale);
    }
}

TEST_CASE("text fit: text that fits is unchanged")
{
    auto f = fitLines(3, 14, 60);
    CHECK(f.pitch == 14); CHECK(f.visibleLines == 3); CHECK_FALSE(f.ellipsize);
    f = fitLines(5, 14, 0);   // no usable region
    CHECK(f.pitch == 14); CHECK(f.visibleLines == 5); CHECK_FALSE(f.ellipsize);
    f = fitLines(1, 14, 5);
    CHECK(f.visibleLines == 1); CHECK_FALSE(f.ellipsize);
}

TEST_CASE("text fit: modest overflow tightens the pitch, never below 85%")
{
    auto f = fitLines(5, 14, 65);   // (65-14)/4 = pitch 12 >= floor 11
    CHECK(f.pitch == 12); CHECK(f.visibleLines == 5); CHECK_FALSE(f.ellipsize);
    CHECK((f.visibleLines - 1) * f.pitch + 14 <= 65);
    f = fitLines(5, 14, 58);        // five lines at floor pitch 11 fit exactly
    CHECK(f.pitch == 11); CHECK(f.visibleLines == 5); CHECK_FALSE(f.ellipsize);
    CHECK((f.visibleLines - 1) * f.pitch + 14 == 58);
    f = fitLines(5, 14, 55);        // five lines would occupy 58 pixels: drop one
    CHECK(f.pitch == 11); CHECK(f.visibleLines == 4); CHECK(f.ellipsize);
    CHECK((f.visibleLines - 1) * f.pitch + 14 <= 55);
}

TEST_CASE("text fit: hard overflow clips to the lines that fit and ellipsizes")
{
    const auto f = fitLines(5, 14, 40);   // floor pitch 11: (40-14)/11+1 = 3 lines
    CHECK(f.pitch == 11); CHECK(f.visibleLines == 3); CHECK(f.ellipsize);
    CHECK((f.visibleLines - 1) * f.pitch + 14 <= 40);
    const auto g = fitLines(4, 14, 14);   // exactly one line of room
    CHECK(g.visibleLines == 1); CHECK(g.ellipsize);
}

#include "../../gui/text_wrap.h"
#include <string>
#include <stdexcept>
TEST_CASE("wrapped font height specification cases")
{
    struct Row { const char* text; int width; unsigned long lines; };
    const Row rows[] = {
        {"",50,1},{"abc",50,1},{"abcd",50,1},{"abcde",50,2},{"abcdef",50,3},
        {"a\nb",50,1},{"a\nb",10,3},{"aaa bbb",71,1},{"aaa bbb",70,2},
        {"aaa bbb",40,3},{"aaa bbb ccc",75,3},{"aaa bbb ccc",40,4},
        {"abcdefgh",35,4},{"abcdefgh",5,10},{"abcdefgh",0,1},{"abcdefgh",-5,1},
        {"verylongword b",50,3},{"verylongword bb cc",50,4},{"a verylongword",50,3},
        {"aaa bbb\nccc ddd",40,4},{"aaa\nbbb",30,3},{"abcdefgh\nij",40,3},
        {"aaa	bbb",40,3},{"aaaa ",40,3},{"aa  bb",30,3},
        {"a verylongword b",50,4},{" aaaaaaa b",50,3}
    };
    std::size_t measurements = 0;
    auto width = [&measurements](std::string_view text) {
        if (++measurements > 4096) throw std::runtime_error("wrapping did not make progress");
        int largest = 0, current = 0;
        for (char c : text) {
            if (c == '\n') { largest = std::max(largest, current); current = 0; }
            else current += 10;
        }
        return std::max(largest, current);
    };
    for (const auto& row : rows) {
        measurements = 0;
        CAPTURE(row.text);
        CAPTURE(row.width);
        CHECK(mc2::gui::wrappedLineCount(row.text, row.width, width) == row.lines);
    }
}
TEST_CASE("wrapped font retains the newline byte at the line capacity")
{
    auto width = [](std::string_view text) {
        std::size_t maximum = 0, current = 0;
        for (char c : text) {
            if (c == '\n') { maximum = std::max(maximum, current); current = 0; }
            else current += 10;
        }
        return std::max(maximum, current);
    };
    CHECK(mc2::gui::wrappedLineCount("\n" + std::string(2046, 'a'), 10, width) == 3);
    CHECK(mc2::gui::wrappedLineCount("\n" + std::string(2046, 'a'), 20460, width) == 2);
    CHECK(mc2::gui::wrappedLineCount(std::string(2046, 'a'), 20460, width) == 2);
}

TEST_CASE("wrapped font follows the supplied multibyte character steps")
{
    const std::string text = "\x81@x";
    const auto width = [](std::string_view value) { return value.size() * 10; };
    const auto next = [&text](std::size_t at) {
        return at + (static_cast<unsigned char>(text[at]) == 0x81 ? 2 : 1);
    };
    const auto lead = [](unsigned char byte) { return byte == 0x81; };
    CHECK(mc2::gui::wrappedLineCount(text, 10, width, next, lead) == 4);
}

TEST_CASE("wrapped line count follows the break finder")
{
	int calls = 0;
	// Stand-in: a line ends after '\n', or where the text ends.
	auto afterNewline = [&calls](const char* text, int count) {
		++calls;
		int used = 0;
		while (used < count)
		{
			if (text[used++] == '\n')
				break;
		}
		return used;
	};

	CHECK(countLinesWith("", 0, afterNewline) == 0);
	CHECK(calls == 0);
	CHECK(countLinesWith("one", 3, afterNewline) == 1);
	CHECK(countLinesWith("one\ntwo\nsix", 11, afterNewline) == 3);
	CHECK(countLinesWith("one\ntwo", 4, afterNewline) == 1); // stops at the given length

	// The second break returns 0: the first line still counts and the loop ends.
	calls = 0;
	auto stuckAfterFirst = [&calls](const char*, int) { return ++calls == 1 ? 2 : 0; };
	CHECK(countLinesWith("abcdef", 6, stuckAfterFirst) == 1);
	CHECK(calls == 2);
}
