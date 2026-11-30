//-------------------------------------------------------------------------------------------------
// EditorDebugView.cpp -- see EditorDebugView.h.
//-------------------------------------------------------------------------------------------------
#include "stdafx.h"
#include "EditorDebugView.h"
#include "resource.h"
#include "newsinglemission.h"   // EditorInstallPath
#include "../RenderCore/EngineView.h"

#include <stdio.h>
#include <string.h>
#include <string>

namespace
{
	using RenderCore::ViewMode;

	struct Mode { const char* label; const char* key; ViewMode mode; };
	const Mode kModes[] = {
		{ "Lit",                  "lit",      ViewMode::Visual },
		{ "Untextured (clay)",    "clay",     ViewMode::Clay },
		{ "Albedo only (unlit)",  "albedo",   ViewMode::AlbedoOnly },
		{ "Normals",              "normals",  ViewMode::Normals },
		{ "Lighting only",        "lighting", ViewMode::LightingOnly },
	};
	const int kModeCount = static_cast<int>(sizeof(kModes) / sizeof(kModes[0]));

	struct Category { const char* label; const char* key; uint32_t bit; };
	const Category kCategories[] = {
		{ "Terrain",          "terrain", RenderCore::kSceneTerrain },
		{ "Water",            "water",   RenderCore::kSceneWater },
		{ "Props/buildings",  "props",   RenderCore::kSceneProps },
		{ "Trees/foliage",    "trees",   RenderCore::kSceneTrees },
		{ "Mechs/vehicles",   "mechs",   RenderCore::kSceneMechs },
		{ "Sky",              "sky",     RenderCore::kSceneSky },
		{ "Fog/post",         "fog",     RenderCore::kSceneFogPost },
	};
	const int kCategoryCount = static_cast<int>(sizeof(kCategories) / sizeof(kCategories[0]));

	int  s_mode = 0;
	bool s_cliActive = false;   // a command-line override is never written back
	std::string s_cliView, s_cliHide;

	std::string settingsFile() { return EditorInstallPath("editor_debug_view.txt"); }

	int modeFromKey( const char* key )
	{
		for (int i = 0; i < kModeCount; ++i)
			if (_stricmp(kModes[i].key, key) == 0) return i;
		return -1;
	}

	void apply()
	{
		RenderCore::sceneDebugView().mode = kModes[s_mode].mode;
	}

	void save()
	{
		if (s_cliActive) return;
		FILE* f = fopen(settingsFile().c_str(), "w");
		if (!f) return;
		fprintf(f, "mode=%s\nvisible=%u\n", kModes[s_mode].key, static_cast<unsigned>(RenderCore::sceneDebugView().visible));
		fclose(f);
	}
}

namespace EditorDebugView
{
	int ModeCount() { return kModeCount; }
	const char* ModeLabel( int index ) { return (index >= 0 && index < kModeCount) ? kModes[index].label : ""; }
	int CurrentMode() { return s_mode; }

	void SetMode( int index )
	{
		if (index < 0 || index >= kModeCount) return;
		s_mode = index;
		apply();
		save();
	}

	int CategoryCount() { return kCategoryCount; }
	const char* CategoryLabel( int index ) { return (index >= 0 && index < kCategoryCount) ? kCategories[index].label : ""; }

	bool CategoryVisible( int index )
	{
		return index >= 0 && index < kCategoryCount && RenderCore::sceneCategoryVisible(kCategories[index].bit);
	}

	void ToggleCategory( int index )
	{
		if (index < 0 || index >= kCategoryCount) return;
		RenderCore::sceneDebugView().visible ^= kCategories[index].bit;
		apply();
		save();
	}

	void SetCliOverride( const char* view, const char* hide )
	{
		if (view) s_cliView = view;
		if (hide) s_cliHide = hide;
		s_cliActive = !s_cliView.empty() || !s_cliHide.empty();
	}

	void Load()
	{
		RenderCore::SceneDebugView& dv = RenderCore::sceneDebugView();
		if (FILE* f = fopen(settingsFile().c_str(), "r"))
		{
			char line[128];
			while (fgets(line, sizeof(line), f))
			{
				char key[64] = {};
				unsigned visible = 0;
				if (sscanf(line, "mode=%63s", key) == 1) { const int m = modeFromKey(key); if (m >= 0) s_mode = m; }
				else if (sscanf(line, "visible=%u", &visible) == 1) dv.visible = visible & RenderCore::kSceneAllCategories;
			}
			fclose(f);
		}
		if (s_cliActive)
		{
			if (!s_cliView.empty()) { const int m = modeFromKey(s_cliView.c_str()); s_mode = m >= 0 ? m : 0; }
			if (!s_cliHide.empty())
			{
				dv.visible = RenderCore::kSceneAllCategories;
				for (int i = 0; i < kCategoryCount; ++i)
					if (strstr(s_cliHide.c_str(), kCategories[i].key)) dv.visible &= ~kCategories[i].bit;
			}
		}
		apply();
	}
}
