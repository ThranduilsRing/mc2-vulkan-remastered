#pragma once
#include <string>
#include <string_view>

namespace mc2::mission_name {
// The mission being loaded, as a lowercase stem ("mc2_18"). The campaign and saved games do not set the command line's mission name.
inline std::string currentMission;
inline void setMission(std::string_view name) {
    if (const auto slash = name.find_last_of("/\\"); slash != name.npos) name.remove_prefix(slash + 1);
    currentMission.assign(name.substr(0, name.find('.')));
    for (char& c : currentMission) if (c >= 'A' && c <= 'Z') c += 32;
}
}
// Tree code and older callers spell it canopy::currentMission: the same object.
namespace mc2::canopy {
using mc2::mission_name::currentMission;
using mc2::mission_name::setMission;
}
