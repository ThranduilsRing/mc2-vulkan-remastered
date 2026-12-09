# Edit a mission with the Mission Editor

The Mission Editor is part of the game: it opens a mission in `mc2.exe` with the simulation paused and gives you windows to shape the terrain, place objects and write objectives. This page opens the stock mission `mc2_01`, raises a hill, plants a tree, adds an objective, saves the result as a new mission and plays it.

![The Tools window and the Brush settings after raising ground in mc2_01](../images/mission-editor-tools.jpg)

## Requirements

| What | Detail |
|---|---|
| The game | Release 0.1.2 or later, unpacked. `Mission Editor.exe` sits next to `mc2.exe`. |
| Graphics card | One that runs the game. The editor draws with the game's renderer. |
| Where you run commands | A Command Prompt in the game folder (in File Explorer: click the address bar, type `cmd`, press Enter). |

## Concepts

- **The editor is the game in another mode.** `mc2.exe --editor` starts it. `Mission Editor.exe` is a launcher that runs `mc2.exe --editor` from its own folder and passes on anything you type after it.
- **A mission is two files.** `data/missions/<name>.fit` (the mission description) and `data/missions/<name>.pak` (terrain and objects) always travel together.
- **Save As makes a new mission.** Stock missions stay untouched; your copy is written as loose files in the game folder, which win over the packed stock files.

## Using the tool

### 1. Open a stock mission

Run this from the game folder:

```
mc2.exe --editor -mission mc2_01
```

`"Mission Editor.exe" -mission mc2_01` does the same. Wait for the map to load. A window named **Tools** opens on the left. Its first line reads `Mission Editor | simulation paused`.

If nothing opens, use `run-editor.bat` in the game folder. It is three lines and keeps the editor's error output:

```
@echo off
cd /d "%~dp0" || exit /b 1
"mc2.exe" --editor %* 2>editor-stderr.log
```

### 2. Raise a hill

In **Tools**, open **Terrain editing**. In the **Brush** list choose **Raise**. Hold the left mouse button and drag over the map; each drag raises the ground under the brush, and a few passes make a visible hill. **Radius** and **Strength** sliders sit under the list. The list also holds **Lower**, **Flatten**, **Smooth** and **Paint tile**.

When you are done, choose **Select objects** in the **Brush** list to put the brush away.

### 3. Place a tree

In **Tools**, click **Place Tool**. In the **Place Tool** window, type `birch` in **Search objects**, open **Object type** and pick **Small Birch**. Click **Place on map**, then click the map next to the hill.

### 4. Add an objective

In **Tools**, click **Objectives**, then **Add objective**. Fill in the text and the trigger in the new row.

![The Objectives window with one objective added](../images/mission-editor-objectives.jpg)

### 5. Save it as a new mission

In **Tools**, click **Save As**. Type `howtoc_demo` in **Mission file name** and click **Save new mission**. The name may hold only lower-case letters, digits, `_` and `-`; the button stays grey for any other name, or for one already in use.

## How it works

Save writes the mission into the game folder, not into the packed stock data:

```
data/missions/howtoc_demo.fit
data/missions/howtoc_demo.pak
```

The game looks a file up by its path and loose files win over the `.mc2pak` archives, so the saved mission is found by name from then on. The editor prints one line to its error output for each save:

```
[MISSION_SAVE v1] path=<game folder>\data\missions\howtoc_demo.pak winner=...
```

A mod can carry the same two files under `mods/<mod folder>/data/missions/`. When you open a mission that came from a mod, Save writes back into that mod's folder.

## Check it worked

1. Close the editor and reopen the mission:

   ```
   mc2.exe --editor -mission howtoc_demo
   ```

   The hill and the tree are still there.

2. Play it:

   ```
   mc2.exe -mission howtoc_demo
   ```

![The saved mission howtoc_demo in play, the hill seen from a low camera](../images/mission-editor-playtest.jpg)

## Best practices

**Do**
- Use **Save As** with a new name for anything you want to keep or share.
- Keep the `.fit` and the `.pak` of a mission together.
- Test the saved copy in play before you share it.

**Don't**
- Save over a stock mission. If you did, **Revert to shipped** in **Tools** removes the loose copy and the stock mission is used again.
- Start the old standalone editor from an earlier install. Use `Mission Editor.exe` from this release or `mc2.exe --editor`.

**Debugging**
- Run `run-editor.bat` and read `editor-stderr.log`. Attach it to a bug report.
- The status line at the bottom of **Tools** shows `Saved to <path>` or the reason a save failed.

## Limits

- The in-game editor opens existing missions only. To start a new map, open a stock mission and **Save As** under a new name.
- A new mission does not appear in a campaign by itself. See [add-a-mission.md](../add-a-mission.md) and [add-a-campaign.md](../add-a-campaign.md).
- Some stock missions cannot be re-saved cleanly. Test the saved copy before you share it.

## Verification

- Run on a release install: open, **Raise** brush, **Place Tool** (Small Birch), **Objectives**, **Save As**, reopen, and play-test (the three pictures on this page).
- Read in code, not run: **Lower**, **Flatten**, **Smooth**, **Paint tile**, the **Search objects** box, **Revert to shipped**, and the `[MISSION_SAVE v1]` line.

## Related

- [add-a-mission.md](../add-a-mission.md): put a mission in a mod and start it from the menu
- [add-a-campaign.md](../add-a-campaign.md): chain missions into a campaign
- [debug-tools.md](debug-tools.md): what to send with a bug report
- [Editors and tools index](README.md)
