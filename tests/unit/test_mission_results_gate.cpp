#include "doctest.h"
#include "../../code/mission_results_gate.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

TEST_CASE("results countdown: a network peer ends on the same tick whether it is headless or not (Astra HIGH 12-19 #24)") {
	for (bool latch : {false, true})
		CHECK(resultsCountdownDone(true, true, latch) == resultsCountdownDone(true, false, latch));
	CHECK(resultsCountdownDone(true, false, false));    // the natural mission end is the end on every peer
	CHECK_FALSE(resultsCountdownDone(false, false, false));   // single player still waits for the results screen latch
	CHECK_FALSE(resultsCountdownDone(false, true, false));
	CHECK(resultsCountdownDone(false, false, true));
}

TEST_CASE("chat overlay: each message sizes its text box from its own line count (Astra HIGH 12-19 #25)") {
	std::ifstream input(std::filesystem::path(MC2_REPO_ROOT) / "code/controlgui_chat.cpp");
	REQUIRE(input.good());
	const std::string text(std::istreambuf_iterator<char>(input), {});
	CHECK(text.find("chatInfos->messageLength") == std::string::npos);   // the oldest entry's length, for every row
	CHECK(text.find("chatInfos[i].messageLength * oldHeight") != std::string::npos);
}
