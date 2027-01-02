#include "doctest.h"
#include "mission_end.h"
#include <set>
#include <string_view>

TEST_CASE("every mission end reason has its own name") {
	std::set<std::string_view> seen;
	for (int i = 0; i < static_cast<int>(MissionEnd::Count_); ++i) {
		const auto n = name(static_cast<MissionEnd>(i));
		CHECK_FALSE(n.empty());
		CHECK(seen.insert(n).second);
	}
	CHECK(seen.size() == static_cast<std::size_t>(MissionEnd::Count_));
}
