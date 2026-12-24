// Trigger path: mclib/floathelp.cpp.
// FloatHelp::getTextStringLength from a source slice of the production file; the two text calls are doubles (they need a renderer).
#include "dstd.h"
#include "doctest.h"

#include <string>

namespace floathelp_text_size {
struct FloatHelp {
	static void getTextStringLength (char* text, DWORD color, float scale, bool proportional, bool bold, bool italic,
									 bool wordWrap, DWORD& width, DWORD& height);
};

constexpr int gosFontHandle = 5;
constexpr float gosFontScale = 1.5f;
int attributeCalls = 0, lengthCalls = 0;

void gos_TextSetAttributes (int font, DWORD color, float size, bool wordWrap, bool proportional, bool bold, bool italic)
{
	++attributeCalls;
	CHECK(font == gosFontHandle);
	CHECK(color == 0xff102030);
	CHECK(size == gosFontScale);
	CHECK(wordWrap);
	CHECK(proportional);
	CHECK_FALSE(bold);
	CHECK_FALSE(italic);
}

void gos_TextStringLength (DWORD* width, DWORD* height, const char* text, ...)
{
	++lengthCalls;
	CHECK(attributeCalls == 1);
	CHECK(std::string(text) == "A");
	*height = 22;
	*width = 11;
}

#include "floathelp_text_size.inc"
}

TEST_CASE("FloatHelp/an empty text measures 0 x 0 without a length call")
{
	using namespace floathelp_text_size;
	DWORD width = 77, height = 77;
	char empty[] = "", letter[] = "A";

	attributeCalls = lengthCalls = 0;
	FloatHelp::getTextStringLength(empty, 0xff102030, 1.0f, true, false, false, true, width, height);
	CHECK(attributeCalls == 1);
	CHECK(lengthCalls == 0);
	CHECK(width == 0);
	CHECK(height == 0);

	attributeCalls = lengthCalls = 0;
	FloatHelp::getTextStringLength(letter, 0xff102030, 1.0f, true, false, false, true, width, height);
	CHECK(attributeCalls == 1);
	CHECK(lengthCalls == 1);
	CHECK(width == 11);
	CHECK(height == 22);
}

TEST_CASE("FloatHelp/aliased outputs retain the measured height")
{
	using namespace floathelp_text_size;
	DWORD size = 77;
	char letter[] = "A";
	attributeCalls = lengthCalls = 0;
	FloatHelp::getTextStringLength(letter, 0xff102030, 1.0f, true, false, false, true, size, size);
	CHECK(attributeCalls == 1);
	CHECK(lengthCalls == 1);
	CHECK(size == 22);
}
