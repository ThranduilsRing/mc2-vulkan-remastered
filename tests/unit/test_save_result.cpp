// A failed save names itself: each failure has its own sentence, a success has none (offline).
#include "doctest.h"
#include "../../code/save_result.h"
#include <set>
#include <string_view>

TEST_CASE("save result sentences")
{
    CHECK(saveFailureText(SaveResult::written).empty());
    CHECK(saveFailureText(SaveResult::notInNetGame).empty());
    std::set<std::string_view> seen;
    for (const auto failure : {SaveResult::noName, SaveResult::noRoom, SaveResult::writeFailed, SaveResult::encodeFailed}) {
        const auto text = saveFailureText(failure);
        CHECK_FALSE(text.empty());
        CHECK(seen.insert(text).second);
    }
}
