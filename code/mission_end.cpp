#include "mission_end.h"
#include "mission.h"
#include "mechcmd2_internal.h"

namespace {
std::string_view s_pending;
}

void clearMissionDebugObjects()
{
	for (long i = 0; i < 3; i++) {
		DebugGameObject[i] = nullptr;
		if (DebugWindow[i + 1])
			DebugWindow[i + 1]->clear();
	}
}

void endMission(MissionEnd why, bool initLogistics)
{
	clearMissionDebugObjects();
	s_pending = name(why);
	mission->destroy(initLogistics);
	s_pending = {};
}

std::string_view takeMissionEndReason()
{
	const std::string_view why = s_pending.empty() ? std::string_view{"unnamed"} : s_pending;
	s_pending = {};
	return why;
}
