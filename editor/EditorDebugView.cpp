//-------------------------------------------------------------------------------------------------
// EditorDebugView.cpp -- see EditorDebugView.h.
//-------------------------------------------------------------------------------------------------
#include "stdafx.h"
#include "EditorDebugView.h"
#include "resource.h"
#include "newsinglemission.h"   // EditorInstallPath
#include "../RenderCore/EngineView.h"

#include <string>

namespace
{
	std::string settingsFile() { return EditorInstallPath("editor_debug_view.txt"); }

	bool s_cliActive = false;   // a command-line override is never written back
	std::string s_cliView, s_cliHide;
}

namespace EditorDebugView
{
	int ModeCount() { return RenderCore::sceneDebugModeCount(); }   // Wireframe drops off where the device cannot draw it
	const char* ModeLabel( int index ) { return RenderCore::sceneDebugModeSupported(index) ? RenderCore::kSceneDebugModes[index].label : ""; }
	int CurrentMode()
	{
		const int i = RenderCore::sceneDebugModeIndex(RenderCore::sceneDebugView().mode);
		return i < ModeCount() ? i : 0;
	}

	void SetMode( int index )
	{
		if (!RenderCore::sceneDebugModeSupported(index)) return;
		RenderCore::sceneDebugView().mode = RenderCore::kSceneDebugModes[index].mode;
		RenderCore::saveSceneDebugSettings(settingsFile().c_str());
	}

	int CategoryCount() { return RenderCore::kSceneDebugCategoryCount; }
	const char* CategoryLabel( int index )
	{
		return (index >= 0 && index < RenderCore::kSceneDebugCategoryCount) ? RenderCore::kSceneDebugCategories[index].label : "";
	}

	bool CategoryVisible( int index )
	{
		return index >= 0 && index < RenderCore::kSceneDebugCategoryCount &&
		       RenderCore::sceneCategoryVisible(RenderCore::kSceneDebugCategories[index].bit);
	}

	void ToggleCategory( int index )
	{
		if (index < 0 || index >= RenderCore::kSceneDebugCategoryCount) return;
		RenderCore::sceneDebugView().visible ^= RenderCore::kSceneDebugCategories[index].bit;
		RenderCore::saveSceneDebugSettings(settingsFile().c_str());
	}

	void SetCliOverride( const char* view, const char* hide )
	{
		if (view) s_cliView = view;
		if (hide) s_cliHide = hide;
		s_cliActive = !s_cliView.empty() || !s_cliHide.empty();
	}

	void Load()
	{
		// The shared reader applies the saved choice, then the command-line override (session only, never saved).
		RenderCore::loadSceneDebugSettings(settingsFile().c_str(),
			s_cliActive ? s_cliView.c_str() : nullptr, s_cliActive ? s_cliHide.c_str() : nullptr);
	}
}
