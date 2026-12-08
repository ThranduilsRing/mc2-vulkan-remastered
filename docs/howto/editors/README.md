# How do I? Editors and tools

Pages for the editors and tools that come with the game or its source tree. For changing game content (trees, props, mechs, missions) go back to the main [How do I? index](../README.md).

Each page says what I did and what I only read. "Verified by doing" means I ran every step in a scratch copy of the 0.1.2 release.

Editor credit: the Mission Editor and UI Editor are by Methuselas, as in CREDITS.txt.

| Page | What it is for | Where it lives | Status |
|---|---|---|---|
| [mission-editor.md](mission-editor.md) | Build and edit missions: terrain, objects, objectives, save | In the game: `mc2.exe --editor`, or `Mission Editor.exe` | Verified by doing |
| [ui-editor.md](ui-editor.md) | Change menu and HUD screens (FIT files) | `data/defs/ui/packages/default/game/`; the graphical UI Editor is source-only | File edit verified; editor not shipped |
| [asset-viewer.md](asset-viewer.md) | Look at props, mechs, trees and textures | `mc2_asset_viewer.exe`: built from source, not in the release zips; copy it into the game folder | Props verified; textures partly |
| [tree-maker.md](tree-maker.md) | Generate a tree from a JSON preset | `tools/blender_pipeline/tree_maker` (in `modkit`, needs Blender 5.1) | Generation verified; game load via [add-a-tree.md](../add-a-tree.md) |
| [mech-import.md](mech-import.md) | Bake a skinned mech GLB into a static one | `tools/mech_import` (in `modkit`) | Conversion verified; game load not performed |
| [launcher-and-options.md](launcher-and-options.md) | `options.cfg`, windowed mode, saves and logs | The game folder | Locations verified; value changes not performed |
| [debug-tools.md](debug-tools.md) | Debug panels, bookmarks, crash reports | In game, Ctrl+Shift chords | From code reading |

Related pages for adding content: [add-a-mech.md](../add-a-mech.md), [add-a-tree.md](../add-a-tree.md), [add-a-mission.md](../add-a-mission.md), [package-a-mod.md](../package-a-mod.md).
