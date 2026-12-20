// device_enum_pick.h - which gos_Info_GetDeviceName index reads the accepted-device list. Pure so a unit test can drive it.
#pragma once
#include <cstddef>

namespace mc2::deviceenum {

// Every valid index, zero included, names the accepted device at that index; the active device is a separate query (gos_ActiveDeviceName).
constexpr bool fromAcceptedList(int index, std::size_t acceptedCount) { return index >= 0 && static_cast<std::size_t>(index) < acceptedCount; }

}  // namespace mc2::deviceenum
