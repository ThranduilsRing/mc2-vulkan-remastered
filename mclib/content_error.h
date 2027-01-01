#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace mc2::content {
enum class Kind { Texture, Shape, ObjectType, WeaponAmmo, MoveType, Sound, MissionData };

// A file name as content::error and content::limit take it. A file that lives inside a save or a pack has no name:
// File::getFilename() gives nullptr for it, and that is accepted here, so no call site has to check.
class FileName {
public:
	FileName(const char* name) : view_(name ? std::string_view(name) : std::string_view(kNone)) {}
	FileName(std::nullptr_t) : view_(kNone) {}
	FileName(const std::string& name) : view_(name) {}
	FileName(std::string_view name) : view_(name) {}
	std::string_view view() const { return view_; }
	static constexpr const char* kNone = "(inside a save or pack)";
private:
	std::string_view view_;
};

// Recoverable authored-data failures, counted once per (kind, path, message).
void error(Kind kind, FileName path, std::string_view message);
std::size_t count(Kind kind);
void resetMission();
void reportMission(std::string_view mission);
} // namespace mc2::content
