// tests/unit/test_stuff_bounds.cpp
//
// Bounds fixes from the stuff/mlr/msl memory-safety batch. Each case feeds the malformed input that overran before;
// valid data is checked to be unchanged.

#include "doctest.h"

#include <stuff/stuff.hpp>
#include <stuff/mstring.hpp>
#include <msl_text.h>

#include <cstdint>
#include <string>
#include <cstring>
#include <vector>

extern bool g_mc2TestStopFatal; // heap_shim.cpp: cleared to count a STOP the engine only logs
extern int  g_mc2TestStopCount;

TEST_SUITE("StuffBounds")
{

TEST_CASE("MemoryStream: RewindPointer cannot go before the start of the stream")
{
	Stuff::RegisteredClass::InitializeClass();
	Stuff::MemoryStream::InitializeClass();
	{
		unsigned char src[2] = {1, 2};
		Stuff::MemoryStream ms(src, sizeof(src));
		ms.RewindPointer(4);
		CHECK(ms.GetBytesUsed() == 0);
		ms.AdvancePointer(2);
		ms.RewindPointer(1);
		CHECK(ms.GetBytesUsed() == 1);
	}
	Stuff::MemoryStream::TerminateClass();
	Stuff::RegisteredClass::TerminateClass();
}

TEST_CASE("MemoryStream: SetPointer(index) clamps to the stream size")
{
	Stuff::RegisteredClass::InitializeClass();
	Stuff::MemoryStream::InitializeClass();
	{
		unsigned char src[8] = {0};
		Stuff::MemoryStream ms(src, sizeof(src));
		ms.SetPointer(static_cast<DWORD>(100));
		CHECK(ms.GetBytesRemaining() == 0);
		ms.SetPointer(static_cast<DWORD>(3));
		CHECK(ms.GetBytesUsed() == 3);
	}
	Stuff::MemoryStream::TerminateClass();
	Stuff::RegisteredClass::TerminateClass();
}

TEST_CASE("MemoryStream: a write that does not fit a fixed buffer is dropped, a fitting one lands")
{
	Stuff::RegisteredClass::InitializeClass();
	Stuff::MemoryStream::InitializeClass();
	{
		unsigned char buf[8 + 4];
		std::memset(buf, 0xCD, sizeof(buf));
		Stuff::MemoryStream ms(buf, 8);             // canary: bytes 8..11 are not part of the stream
		const unsigned char data[6] = {1, 2, 3, 4, 5, 6};
		ms.WriteBytes(data, 6);
		CHECK(ms.GetBytesUsed() == 6);
		ms.WriteBytes(data, 6);                      // only 2 left
		CHECK(ms.GetBytesUsed() == 6);
		for (int i = 8; i < 12; ++i)
			CHECK(buf[i] == 0xCD);
		ms.WriteBytes(data, 2);                      // exactly what is left
		CHECK(ms.GetBytesRemaining() == 0);
		CHECK(buf[6] == 1);
		CHECK(buf[7] == 2);
	}
	Stuff::MemoryStream::TerminateClass();
	Stuff::RegisteredClass::TerminateClass();
}

TEST_CASE("MString read: a length that exceeds the stream yields an empty string and reports it; a valid one reads")
{
	Stuff::RegisteredClass::InitializeClass();
	Stuff::MemoryStream::InitializeClass();
	{
		auto roundtrip = [](uint32_t length, const char* text, size_t textBytes, const char* initial)
		{
			std::vector<unsigned char> bytes(sizeof(uint32_t) + textBytes);
			std::memcpy(bytes.data(), &length, sizeof(length));
			if (textBytes)
				std::memcpy(bytes.data() + sizeof(length), text, textBytes);
			Stuff::MemoryStream ms(bytes.data(), bytes.size());
			Stuff::MString s(initial);
			ms >> s;
			const char* got = static_cast<const char*>(s);   // an empty MString has a null text
			return std::string(got ? got : "");
		};
		g_mc2TestStopFatal = false;
		g_mc2TestStopCount = 0;
		CHECK(roundtrip(3, "abc", 4, "keep") == "abc");          // valid: 3 chars + NUL
		CHECK(g_mc2TestStopCount == 0);
		CHECK(roundtrip(0xFFFFFFFFu, "", 0, "keep") == "");      // length+1 wraps to 0
		CHECK(roundtrip(64, "ab", 3, "keep") == "");             // longer than the data that follows
		CHECK(g_mc2TestStopCount == 2);                          // each malformed length is reported
		g_mc2TestStopFatal = true;
	}
	Stuff::MemoryStream::TerminateClass();
	Stuff::RegisteredClass::TerminateClass();
}

TEST_CASE("RegisteredClass: a class is found by id while it is initialized and knows its ancestors")
{
	using Stuff::MemoryStream;
	using Stuff::RegisteredClass;
	RegisteredClass::InitializeClass();
	MemoryStream::InitializeClass();
	{
		unsigned char src[1] = {0};
		MemoryStream ms(src, sizeof(src));
		CHECK(RegisteredClass::FindClassData(Stuff::MemoryStreamClassID) == MemoryStream::DefaultData);
		CHECK(ms.IsDerivedFrom(Stuff::MemoryStreamClassID));
		CHECK(ms.IsDerivedFrom(MemoryStream::DefaultData));
		CHECK(ms.IsDerivedFrom(Stuff::RegisteredClassClassID));
		CHECK(ms.IsDerivedFrom(RegisteredClass::DefaultData));
		CHECK_FALSE(ms.IsDerivedFrom(Stuff::FileStreamClassID));   // never initialized in this program
	}
	MemoryStream::TerminateClass();
	CHECK(RegisteredClass::FindClassData(Stuff::MemoryStreamClassID) == nullptr);
	RegisteredClass::TerminateClass();
}

TEST_CASE("ASE nextLineAfterFirstNewline: missing newline, long line, valid line")
{
	char out[16];
	std::memset(out, 'x', sizeof(out));
	mc2::msl::nextLineAfterFirstNewline("no newline here", out, sizeof(out));
	CHECK(out[0] == 0);

	mc2::msl::nextLineAfterFirstNewline("head\nbody\ntail", out, sizeof(out));
	CHECK(std::strcmp(out, "body") == 0);

	mc2::msl::nextLineAfterFirstNewline("head\nlast line without newline", out, sizeof(out));   // 25 chars, 15 fit
	CHECK(std::strlen(out) == 15);
	CHECK(std::strncmp(out, "last line witho", 15) == 0);
}

TEST_CASE("clampFrameIndex: valid frames unchanged, out-of-range clamp to the track")
{
	CHECK(mc2::msl::clampFrameIndex(0, 10) == 0);
	CHECK(mc2::msl::clampFrameIndex(9, 10) == 9);
	CHECK(mc2::msl::clampFrameIndex(10, 10) == 9);
	CHECK(mc2::msl::clampFrameIndex(-3, 10) == 0);
	CHECK(mc2::msl::clampFrameIndex(5, 0) == 0);
}

}
