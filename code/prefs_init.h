// prefs_init.h - deterministic preference initialization (replaces the hardware sniffer).
//
// options.cfg missing: write one fixed default set, the old sniffer's top tier (hiprefs.cfg), to
// orgprefs.cfg and options.cfg, overwriting like the sniffer's CopyFile(..., false) did. If the install
// lacks hiprefs.cfg, fall back to minprefs.cfg (the old pre-sniffer seed).
// options.cfg present: never touched. orgprefs.cfg missing (recovery file): seeded from minprefs.cfg
// without overwrite, exactly as the old CopyFile(..., true) did. File names are lowercase (Linux case).
#pragma once
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

namespace mc2::prefs {

inline bool copyPref(const std::filesystem::path& src, const std::filesystem::path& dst, bool failIfExists)
{
	std::error_code ec;
	const auto opt = failIfExists ? std::filesystem::copy_options::none : std::filesystem::copy_options::overwrite_existing;
	return std::filesystem::copy_file(src, dst, opt, ec) && !ec;
}

// A fresh install ships with non-weapon effects (weather, rain, dust, muzzle flash, footprints, smoke) ON,
// whichever tier file seeded it: minprefs.cfg carries "UseNonWeaponEffects = false" for low-end hardware.
inline void forceNonWeaponEffectsOn(const std::filesystem::path& cfg)
{
	std::ifstream in(cfg, std::ios::binary);  // path-audit: loose-only (install-root cfg)
	std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	in.close();
	static const std::string key = "UseNonWeaponEffects";
	size_t at = text.find(key);
	if (at == std::string::npos) return;
	size_t eq = text.find('=', at);
	size_t eol = text.find_first_of("\r\n", at);
	if (eq == std::string::npos || eq > eol) return;
	size_t end = eol == std::string::npos ? text.size() : eol;
	text.replace(eq + 1, end - eq - 1, " TRUE");
	std::ofstream(cfg, std::ios::binary | std::ios::trunc) << text;
}

// Returns true when options.cfg was created by this call.
inline bool initPreferences(const std::filesystem::path& dir)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	bool created = false;
	if (!fs::exists(dir / "options.cfg", ec)) {
		const fs::path src = fs::exists(dir / "hiprefs.cfg", ec) ? dir / "hiprefs.cfg" : dir / "minprefs.cfg";
		copyPref(src, dir / "orgprefs.cfg", false);
		created = copyPref(src, dir / "options.cfg", false);
		forceNonWeaponEffectsOn(dir / "orgprefs.cfg");
		forceNonWeaponEffectsOn(dir / "options.cfg");
	}
	if (!fs::exists(dir / "orgprefs.cfg", ec))
		copyPref(dir / "minprefs.cfg", dir / "orgprefs.cfg", true);
	if (!fs::exists(dir / "prefs.cfg", ec))
		std::ofstream(dir / "prefs.cfg", std::ios::binary).close();
	return created;
}

}  // namespace mc2::prefs
