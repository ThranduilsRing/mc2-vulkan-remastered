#include "doctest.h"
#include "../../GameOS/gameos/player_log.h"

#include <fstream>

TEST_CASE("player log keeps exactly one previous session") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "mc2-player-log-test";
    fs::create_directories(dir);
    const auto current = (dir / "mc2.log").string();
    const auto previous = (dir / "mc2.prev.log").string();
    std::ofstream(current) << "last session";
    std::ofstream(previous) << "older session";

    auto* log = openPlayerLog(current.c_str(), previous.c_str());
    REQUIRE(log);
    std::fputs("new", log);
    std::fclose(log);
    std::string line;
    std::getline(std::ifstream(previous), line);
    CHECK(line == "last session");
    CHECK(fs::file_size(current) == 3);

    const auto invalid = (dir / "missing" / "mc2.log").string();
    CHECK(openPlayerLog(invalid.c_str(), previous.c_str()) == nullptr);
    fs::remove(current);
    fs::remove(previous);
    fs::remove(dir);
}
