#pragma once
// A mission is ended through endMission(): the reason is named once, and the debug object pointers
// (which point into the mission being ended) are cleared at every end.
#include <array>
#include <string_view>

enum class MissionEnd {
	Result,          // the mission ended with a win, loss or draw
	Abort,           // the player aborted the mission
	Restart,
	StartAnother,    // torn down to start a different mission
	QuickLoad,
	LoadRefused,     // a load or a saved game was refused after the teardown began
	MatchStopped,
	ServerDropped,
	CampaignOver,
	EditorTest,
	Quit,
	Count_           // not a reason: the number of reasons
};

constexpr std::string_view name(MissionEnd why) {
	switch (why) {
	case MissionEnd::Result:        return "Result";
	case MissionEnd::Abort:         return "Abort";
	case MissionEnd::Restart:       return "Restart";
	case MissionEnd::StartAnother:  return "StartAnother";
	case MissionEnd::QuickLoad:     return "QuickLoad";
	case MissionEnd::LoadRefused:   return "LoadRefused";
	case MissionEnd::MatchStopped:  return "MatchStopped";
	case MissionEnd::ServerDropped: return "ServerDropped";
	case MissionEnd::CampaignOver:  return "CampaignOver";
	case MissionEnd::EditorTest:    return "EditorTest";
	case MissionEnd::Quit:          return "Quit";
	case MissionEnd::Count_:        break;
	}
	return {};
}

// Clears DebugGameObject[0..2] and the three debug windows; absent windows (headless, quit) are skipped.
void clearMissionDebugObjects();

// Ends the global mission. The reason is handed to Mission::destroy for that one call.
void endMission(MissionEnd why, bool initLogistics = true);

// Read by Mission::destroy: the reason of the call in progress, "unnamed" when it did not come through endMission.
std::string_view takeMissionEndReason();
