#pragma once
// Pure choice of the loadout list lines that are not plain installed components (no screen code).
// LogisticsVariant::getSensorID()/getECM() also return the INSTALLED component, which setComponents()
// already lists, so the extra line is only for built-in electronics that are not installed components.
#include <optional>

namespace mc2::loadout_list {

struct ExtraElectronicsLines {
	int sensorId = 0;	// 0 = no extra sensor line
	int ecmId = 0;		// 0 = no extra ECM line
};

inline ExtraElectronicsLines electronicsExtraLines(bool sensorInstalled, bool ecmInstalled,
	std::optional<int> sensorId, std::optional<int> ecmId)
{
	ExtraElectronicsLines r;
	if (!sensorInstalled && sensorId.value_or(-1) > 0)
		r.sensorId = *sensorId;
	if (!ecmInstalled && ecmId.value_or(-1) > 0)
		r.ecmId = *ecmId;
	return r;
}

// Jump jets, sensors and ECM are named without the "n/n" count in front.
inline bool lineShowsCount(bool isJumpJet, bool isSensor, bool isEcm)
{
	return !(isJumpJet || isSensor || isEcm);
}

}  // namespace mc2::loadout_list
