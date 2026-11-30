//-------------------------------------------------------------------------------------------------
// EditorDebugView.h -- the editor's View dropdown and category toggles. They drive the shared
// renderer state RenderCore::sceneDebugView() (RenderCore/EngineView.h), the same state, mode
// list, category list and settings reader the game uses, so the editor has no render path or
// table of its own for them. The choice persists across editor sessions in editor_debug_view.txt
// next to the editor (not the game's options.cfg).
//-------------------------------------------------------------------------------------------------
#ifndef EDITOR_DEBUG_VIEW_H
#define EDITOR_DEBUG_VIEW_H

#include <cstdint>

namespace EditorDebugView
{
	int         ModeCount();                  // the offered modes (RenderCore::sceneDebugModeCount)
	const char* ModeLabel( int index );
	int         CurrentMode();                 // index into the shared mode list
	void        SetMode( int index );          // applies and persists

	int         CategoryCount();
	const char* CategoryLabel( int index );
	bool        CategoryVisible( int index );
	void        ToggleCategory( int index );   // applies and persists

	// Command line (captures): -debug-view=<lit|clay|albedo|normals|lighting|wireframe>,
	// -debug-hide=<terrain,water,props,trees,mechs,sky,fog>. Overrides the saved choice for this
	// session and is never saved.
	void        SetCliOverride( const char* view, const char* hide );

	// Restores the saved choice (then the command-line override) into the shared renderer state.
	void        Load();
}

#endif // EDITOR_DEBUG_VIEW_H
