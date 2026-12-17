// mod_clip_fields.h -- MODDING-12.1: a mod chassis names its own walk/idle clips in the [Import]
// block of its mech .ini (WalkClip / IdleClip). Pure (std only): the name rules and the gesture
// mapping; mech3d_type.cpp does the file lookup and logs the named error.
#pragma once
#include <string>
#include <string_view>

namespace mc2clip {

struct ModClips {
	std::string walk;   // base name of <name>.agl / <name>.ase in data/tgl; empty = not set
	std::string idle;
};

// Empty when the name is usable, else the reason. A clip is a bare file base name in data/tgl.
inline std::string invalidReason(std::string_view name)
{
	if (name.empty()) return "empty name";
	if (name.find_first_of("/\\:") != std::string_view::npos || name.find("..") != std::string_view::npos)
		return "must be a bare file name without a path";
	if (name.size() > 120) return "name too long";
	return {};
}

// The clip a gesture suffix (MechAnimationNames entry) is bound to, or nullptr for none.
inline const std::string* clipForSuffix(const ModClips& c, std::string_view suffix)
{
	if (suffix == "Walk" && !c.walk.empty()) return &c.walk;
	if (suffix == "Idle" && !c.idle.empty()) return &c.idle;
	return nullptr;
}

} // namespace mc2clip
