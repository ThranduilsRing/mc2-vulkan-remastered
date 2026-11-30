#pragma once
// Which purchase variants the Mechlopedia lists as helicopters (vehicles come from LogisticsData::getVehicles instead).
inline bool isListedHelicopter(int variantId, bool designerMech, bool vehicleChassis) {
    return variantId < 32768 && designerMech && vehicleChassis;
}
