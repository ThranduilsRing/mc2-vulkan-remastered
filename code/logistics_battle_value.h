#pragma once
// The engine side of the battle value calculator (code/battle_value.h): a logistics variant's value, and the profile read from data/defs/rules/battle_value.fit.
class LogisticsVariant;
namespace mc2bv {
struct Profile;
// The shared profile, read once; nullptr when the file is missing or invalid (callers then show no estimate).
const Profile* loadedProfile();
// Battle value of a mech, vehicle or any variant with components; 0 when there is no profile.
int variantValue(LogisticsVariant& variant);
} // namespace mc2bv
