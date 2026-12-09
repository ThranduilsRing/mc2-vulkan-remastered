# Editors and tools reference

This is the index of the editors and tools that come with MechCommander 2: Vulkan Remaster or with its source code. Each page shows one tool doing one job, with the real file names, the steps and what you should see. For changing game content (trees, props, mechs, missions) start from the main [how-to index](../README.md).

## Concepts

- **The game is the editor.** The Mission Editor runs inside `mc2.exe` (`mc2.exe --editor`). `Mission Editor.exe` in the game folder is a small launcher that starts it.
- **Shipped or source-only.** Some tools ship in the game folder or in its `modkit` folder. The asset viewer and the graphical UI Editor are built from the source code and are not in the release zips.
- **Commands run from a folder.** Each page says whether its commands run from the game folder (the one with `mc2.exe`) or from the `modkit` folder inside it.

## Pages

| Page | What it is for | Where it lives | Verification |
|---|---|---|---|
| [mission-editor.md](mission-editor.md) | Change a mission: terrain, objects, objectives, save under a new name | In the game: `Mission Editor.exe` or `mc2.exe --editor` | Run on a release install |
| [ui-editor.md](ui-editor.md) | Change the text on a menu screen (FIT files) | `data/defs/ui/packages/default/game/` in the game folder; the graphical UI Editor is source-only | File edit run on a release install; UI Editor not run |
| [asset-viewer.md](asset-viewer.md) | Look at props, mechs, trees and textures | `mc2_asset_viewer.exe`, built from source, not in the release | Props and the Textures page run; the Tools pages not run |
| [tree-maker.md](tree-maker.md) | Generate a tree model from a JSON preset | `tools/blender_pipeline/tree_maker` in `modkit` (needs Blender 5.1) | Generation run; the game load is on [add-a-tree.md](../add-a-tree.md) |
| [mech-import.md](mech-import.md) | Bake a skinned mech GLB into a static, assembled GLB | `tools/mech_import` in `modkit` | Conversion run; game load not run |
| [launcher-and-options.md](launcher-and-options.md) | Graphics options, windowed mode, `options.cfg`, saves and logs | The OPTIONS screen, and `options.cfg` in the game folder | File locations and the OPTIONS screen seen; `options.cfg` edits read in code |
| [debug-tools.md](debug-tools.md) | In-game debug panels, camera bookmarks, what to send with a bug report | In a mission, Ctrl+Shift chords | Read in code; not driven |

## Credits

The Mission Editor and the UI Editor are by Methuselas, as `CREDITS.txt` in the game folder says.

## Related

- [add-a-mech.md](../add-a-mech.md), [add-a-tree.md](../add-a-tree.md), [add-a-mission.md](../add-a-mission.md), [package-a-mod.md](../package-a-mod.md)
- [STYLE.md](../STYLE.md): how these pages are written
