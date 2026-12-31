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

TEST_CASE("results page: a script-held mission waits for its script, a stock mission for its primary goals") {
	for (int primary : {0, 1, 2}) {
		CHECK(resultsStatus(false, false, false, primary) == primary);
		CHECK(resultsStatus(true, false, false, primary) == 0);
		CHECK(resultsStatus(true, true, true, primary) == 1);
		CHECK(resultsStatus(true, true, false, primary) == 2);
	}
	CHECK(blackSeconds(blackSeconds(0.0f, true, 1.0f), true, 0.5f) == 1.5f);
	CHECK(blackSeconds(9.0f, false, 1.0f) == 0.0f);
}

TEST_CASE("results headline: the mission's end beats an open goal, and a loss beats done goals") {
	CHECK(endedStatus(true, 5, 0) == 1);    // won as the script ended it, a goal still open
	CHECK(endedStatus(true, 4, 0) == 1);
	CHECK(endedStatus(true, 1, 1) == 2);    // lost, every goal done
	CHECK(endedStatus(true, 2, 0) == 2);
	CHECK(endedStatus(true, 3, 1) == 1);    // a draw keeps the goal list
	CHECK(endedStatus(true, 0, 2) == 2);
	CHECK(endedStatus(false, 5, 0) == 0);   // not ended: the goal list
}

TEST_CASE("results slide: final keyframe uses the screen scale") {
	std::ifstream input(std::filesystem::path(MC2_REPO_ROOT) / "code/controlgui_objectives.cpp");
	REQUIRE(input.good());
	const std::string text(std::istreambuf_iterator<char>(input), {});
	CHECK(text.find("slideRestingDelta(missionResultsMoveInfo[RESULTS_MOVE_COUNT - 1].position") != std::string::npos);
	CHECK(text.find("slideRestingDelta(objectiveMoveInfo[OBJECTVE_MOVE_COUNT - 1].position") != std::string::npos);
}

TEST_CASE("chat overlay: each message sizes its text box from its own line count (Astra HIGH 12-19 #25)") {
	std::ifstream input(std::filesystem::path(MC2_REPO_ROOT) / "code/controlgui_chat.cpp");
	REQUIRE(input.good());
	const std::string text(std::istreambuf_iterator<char>(input), {});
	CHECK(text.find("chatInfos->messageLength") == std::string::npos);   // the oldest entry's length, for every row
	CHECK(text.find("chatInfos[i].messageLength * oldHeight") != std::string::npos);
	CHECK(text.find("chatColor ? chatColor : 0xffffffff") != std::string::npos);
	CHECK(text.find("lineCount -= chatInfos[i].messageLength;   // the entry that overflowed") != std::string::npos);
}

TEST_CASE("timer: ImGui timer path receives the under-two-minute blink and draws its frame") {
	std::ifstream renderInput(std::filesystem::path(MC2_REPO_ROOT) / "code/controlgui_render.cpp");
	REQUIRE(renderInput.good());
	const std::string renderText(std::istreambuf_iterator<char>(renderInput), {});
	CHECK(renderText.find("time > 30 && time <= 120") != std::string::npos);
	CHECK(renderText.find("renderTimerImGui( buffer, color, urgentBlink )") != std::string::npos);
	std::ifstream objInput(std::filesystem::path(MC2_REPO_ROOT) / "code/controlgui_objectives.cpp");
	REQUIRE(objInput.good());
	const std::string objText(std::istreambuf_iterator<char>(objInput), {});
	CHECK(objText.find("unsigned long color, bool urgentBlink") != std::string::npos);
	CHECK(objText.find("if ( urgentBlink )") != std::string::npos);
}
