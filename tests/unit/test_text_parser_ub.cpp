// FIT / CSV / component-row text parsers: shift past the type width, signed char index, null write, unsigned decimal
// through a signed read, truncated rows. Each case is named by its audit finding id (775 lane) so one can be run alone.

#include "doctest.h"

#include "csvfile.h"
#include "fit_number.h"
#include "inifile.h"
#include "component_rules.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace
{
struct FitProbe : FitIniFile
{
	using FitIniFile::booleanToLong;
	using FitIniFile::textToChar;
	using FitIniFile::textToShort;
	using FitIniFile::textToUChar;
	using FitIniFile::textToULong;
	using FitIniFile::textToUShort;
};

struct CsvProbe : CSVFile
{
	using CSVFile::booleanToLong;
	using CSVFile::textToChar;
	using CSVFile::textToLong;
	using CSVFile::textToShort;
	using CSVFile::textToUChar;
	using CSVFile::textToULong;
	using CSVFile::textToUShort;
};

struct TempDir
{
	std::filesystem::path dir;
	TempDir()
	{
		do { dir = std::filesystem::temp_directory_path() / ("ub775-" + std::to_string(std::random_device{}())); }
		while (!std::filesystem::create_directory(dir));
	}
	~TempDir() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
	std::string file(const char* name) const { return (dir / name).string(); }
};
}

TEST_SUITE("TextParserUb")
{

TEST_CASE("ub775 [103] FIT short/char/ushort/uchar hex readers ignore digits past 8 instead of shifting by 32")
{
	FitProbe fit;
	char a[] = "0x100000000";
	CHECK(fit.textToShort(a) == 0);
	char b[] = "0x100000000";
	CHECK(fit.textToChar(b) == 0);
	char c[] = "0x100000000";
	CHECK(fit.textToUShort(c) == 0);
	char d[] = "0x100000000";
	CHECK(fit.textToUChar(d) == 0);
	// in-range values are unchanged
	char e[] = "0xFFFF";
	CHECK(fit.textToShort(e) == -1);
	char f[] = "0x7F";
	CHECK(fit.textToChar(f) == 0x7F);
	char g[] = "0xBEEF";
	CHECK(fit.textToUShort(g) == 0xBEEF);
	char h[] = "0xFE";
	CHECK(fit.textToUChar(h) == 0xFE);
}

TEST_CASE("ub775 [102] FIT boolean skips more than 127 leading spaces without wrapping the index")
{
	// 200 'T' bytes sit before the value: a wrapped negative index lands on them and reads TRUE.
	std::string buf(200, 'T');
	buf += std::string(128, ' ') + "FALSE";
	FitProbe fit;
	CHECK_FALSE(fit.booleanToLong(buf.c_str() + 200));
	CHECK(fit.booleanToLong("  TRUE"));
	CHECK_FALSE(fit.booleanToLong(" 0"));
}

TEST_CASE("ub775 [104] FIT array writers accept an empty array and write only the declaration")
{
	TempDir tmp;
	const auto path = tmp.file("arrays.fit");
	{
		FitIniFile out;
		REQUIRE(out.create(path.c_str()) == NO_ERR);
		out.writeIdLongArray("a", nullptr, 0);
		out.writeIdUShortArray("b", nullptr, 0);
		out.writeIdFloatArray("c", nullptr, 0);
		out.writeIdUCharArray("d", nullptr, 0);
		long l[2] = {1, 2};
		unsigned short us[2] = {3, 4};
		float f[2] = {1.5f, 2.5f};
		unsigned char uc[2] = {5, 6};
		out.writeIdLongArray("e", l, 2);
		out.writeIdUShortArray("g", us, 2);
		out.writeIdFloatArray("h", f, 2);
		out.writeIdUCharArray("i", uc, 2);
		out.close();
	}
	std::ifstream in(path, std::ios::binary);
	const std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	// create() and close() add their own FITini / FITend lines; the arrays sit between them
	const auto first = file.find("l[0] a");
	const auto last = file.find("FITend");
	REQUIRE(first != std::string::npos);
	REQUIRE(last != std::string::npos);
	CHECK(file.substr(first, last - first) ==
	      "l[0] a = \r\nus[0] b = \r\nf[0] c = \r\nuc[0] d = \r\n"
	      "l[2] e = 1,2,\r\nus[2] g = 3,4,\r\nf[2] h = 1.50, 2.50,\r\nuc[2] i = 5, 6,\r\n");
}

TEST_CASE("ub775 [88] CSV column limit is the widest row, not the first")
{
	TempDir tmp;
	const auto path = tmp.file("wide.csv");
	{ std::ofstream out(path, std::ios::binary); out << "a,b\n10,20,30\n"; }
	CSVFile csv;
	REQUIRE(csv.open(path.c_str()) == NO_ERR);
	long v = -1;
	CHECK(csv.readLong(2, 2, v) == NO_ERR);
	CHECK(v == 20);
	csv.close();
}

TEST_CASE("ub775 [89] CSV hex readers ignore digits past 8 instead of shifting by 32")
{
	CsvProbe csv;
	char a[] = "0x100000001";
	CHECK(csv.textToLong(a) == 1);
	char b[] = "0x100000001";
	CHECK(csv.textToULong(b) == 1ul);
	char c[] = "0x100000001";
	CHECK(csv.textToShort(c) == 1);
	char d[] = "0x100000001";
	CHECK(csv.textToUShort(d) == 1);
	char e[] = "0x100000001";
	CHECK(csv.textToChar(e) == 1);
	char f[] = "0x100000001";
	CHECK(csv.textToUChar(f) == 1);
	char g[] = "0x000000001";
	CHECK(csv.textToLong(g) == 1);
	char h[] = "0xFFFFFFFF";
	CHECK(csv.textToULong(h) == 0xFFFFFFFFul);
	// the boolean reader shares the signed-index defect
	std::string buf(200, 'T');
	buf += std::string(128, ' ') + "FALSE";
	CHECK_FALSE(csv.booleanToLong(buf.data() + 200));
}

TEST_CASE("ub775 [100] unsigned decimal FIT values above LONG_MAX read in full, in step with hex")
{
	FitProbe fit;
	char a[] = "4294967295";
	CHECK((fit.textToULong(a) & 0xFFFFFFFFul) == 0xFFFFFFFFul);
	char b[] = "4294967295";
	CHECK((mc2::fit::textToULong(b) & 0xFFFFFFFFul) == 0xFFFFFFFFul);
	char c[] = "2147483648";
	CHECK((fit.textToULong(c) & 0xFFFFFFFFul) == 0x80000000ul);
	char d[] = "0xFFFFFFFF";
	char e[] = "4294967295";
	CHECK(fit.textToULong(d) == fit.textToULong(e));
	// negative text keeps wrapping as before
	char f[] = "-1";
	CHECK(fit.textToULong(f) == static_cast<unsigned long>(-1L));
	char g[] = "42";
	CHECK(fit.textToULong(g) == 42ul);
	CsvProbe csv;
	char h[] = "4294967295";
	CHECK((csv.textToULong(h) & 0xFFFFFFFFul) == 0xFFFFFFFFul);
}

TEST_CASE("ub775 [84] a truncated component row is counted short, so initEXCEL refuses it before a null field")
{
	using namespace mc2::components;
	CHECK(countRowFields("115,") == 1);
	CHECK(countRowFields("115") == 1);
	CHECK(countRowFields("") == 0);
	CHECK(countRowFields("115,weapon,a,1,2,3,4,5,6,7,short") == kRowFieldsThroughRange);
	CHECK(countRowFields("115,weapon,a,1,2,3,4,5,6,7") < kRowFieldsThroughRange);
	// strtok semantics: an empty field is skipped, not counted
	CHECK(countRowFields("1,,2") == 2);
	CHECK(countRowFields("115,\r\n") == 2);
}

} // TEST_SUITE("TextParserUb")
