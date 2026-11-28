#pragma once
// Which purchase variants the Mechlopedia lists as helicopters (vehicles come from LogisticsData::getVehicles instead).
inline bool isListedHelicopter(int variantId, bool primeName, bool designerMech, bool vehicleChassis) {
    return ((variantId >> 16 & 0xff) == 0) && !primeName && designerMech && !vehicleChassis;
}
