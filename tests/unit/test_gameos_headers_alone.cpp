// Trigger paths: GameOS/include/gameos.hpp, GameOS/include/gameos/*.hpp
// Each topic header is also compiled alone: CMakeLists.txt builds one translation unit per header that includes only it.
#include "doctest.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
std::string slurp(const std::filesystem::path& p) {
	std::ifstream f(p, std::ios::binary);
	std::ostringstream ss;
	ss << f.rdbuf();
	return ss.str();
}
}

TEST_CASE("gameos.hpp lists every topic header once, in the order of the text") {
	const std::filesystem::path root(MC2_REPO_ROOT);
	const std::string list = slurp(root / "GameOS/include/gameos.hpp");
	std::size_t topics = 0;
	for (const auto& e : std::filesystem::directory_iterator(root / "GameOS/include/gameos")) {
		const std::string name = e.path().filename().string();
		const std::string text = slurp(e.path());
		INFO("header " << name);
		CHECK(text.rfind("#pragma once", 0) == 0);
		CHECK(text.find("Copyright (C) Microsoft Corporation") != std::string::npos);
		const std::string inc = "#include \"gameos/" + name + "\"";
		const auto first = list.find(inc);
		REQUIRE(first != std::string::npos);
		CHECK(list.find(inc, first + 1) == std::string::npos);
		++topics;
	}
	CHECK(topics > 0);
	// The list order is the old order of the text: no topic is listed before the one it depends on.
	for (const auto& e : std::filesystem::directory_iterator(root / "GameOS/include/gameos")) {
		const std::string text = slurp(e.path());
		std::size_t pos = 0;
		while ((pos = text.find("#include \"", pos)) != std::string::npos) {
			pos += 10;
			const std::string dep = text.substr(pos, text.find('"', pos) - pos);
			if (dep.find('/') != std::string::npos || dep.find(".hpp") == std::string::npos) continue;
			const auto depAt = list.find("gameos/" + dep + "\"");
			const auto selfAt = list.find("gameos/" + e.path().filename().string() + "\"");
			if (depAt == std::string::npos || selfAt == std::string::npos) continue;
			CHECK(depAt < selfAt);
		}
	}
}
