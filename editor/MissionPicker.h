//-------------------------------------------------------------------------------------------------
// MissionPicker.h -- every mission the game can load, grouped, for the editor's start dialog and File > Open.
//
// The listing comes from mclib/mission_catalog.h over the game's own mount (mc2::vfs: packs, loose files, mounted mods)
// plus each mods/<id> folder, so packed missions list and open like loose ones. Opening goes through the game's file system.
// Save never rewrites a pack: it writes a loose override (see mc2::missions::overridePath).
//-------------------------------------------------------------------------------------------------
#pragma once
#include "../mclib/mission_catalog.h"
#include <string>
#include <vector>

class CWnd;

namespace MissionPicker
{
	// Scans the install; logs one [MISSION_SCAN v1] line with the time it took.
	std::vector<mc2::missions::Group> Scan();

	// "mc2_01" or "name@modid" (CLI -pick=). False when nothing in the catalogue matches.
	bool Find(const std::vector<mc2::missions::Group>& groups, const std::string& spec, mc2::missions::Mission& out);

	// Mounts the mission's mod (or stock), sets the key to load and the loose path a save will write.
	void Apply(const mc2::missions::Mission& mission);

	// "Saved to <path>" in the status bar, the index told about the new loose files, and the winner logged.
	void AnnounceSave(const char* pakPath);

	// Modal picker. IDOK: Apply() was called, load g_editorPreselectMission. IDC_MP_BROWSE: caller opens the free file browser.
	int Run(CWnd* parent, const char* preselect = nullptr);
}

// The logical key the next load opens (set by Apply, consumed by the loader) and the loose path its save writes.
extern std::string g_editorPreselectMission;
extern std::string g_editorSaveTarget;
