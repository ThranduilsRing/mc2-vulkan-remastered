# How do I make or change a mission with the Mission Editor?

Goal: open a stock mission in the editor, raise some ground, place a tree, add an objective, save it under a new name and play it.

Status: **verified by doing** for open, terrain brush, Place Tool, objectives, Save As, reopen and play-test. The new-map recipe and the paint-terrain brush are **from code reading, not performed**.

## You need

- The released game, 0.1.2 or later, unpacked. `Mission Editor.exe` must sit next to `mc2.exe`.
- A graphics card that runs the game. The editor is part of the game, not a separate program.

## Start it

The released `Mission Editor.exe` is a small launcher. It starts `mc2.exe --editor` from its own folder.

To open a stock mission directly, run this from the game folder:

```
mc2.exe --editor -mission mc2_01
```

If nothing opens, run `run-editor.bat` and attach `editor-stderr.log` to your bug report.

## Worked example: a hill, a tree and an objective

1. Start the editor on a stock mission as above. Wait for the map to load. A "Tools" window is open on the left.
2. In "Tools", open **Terrain editing**, then **Brush**, and choose **Raise**.
3. Hold the left mouse button and drag over the map. Each drag raises the ground under the brush. A few passes make a visible hill.
4. In "Brush", choose **Select objects** to put the brush away.
5. In "Tools", open **Place Tool**. Click **Object type** and choose `Small Birch###Birch1` from the list. Click **Place on map**, then click the map next to the hill.
6. In "Tools", open **Objectives** and click **Add objective**. Fill in the text and the trigger in the new row.
7. In "Tools", click **Save As**. Type `howtoc_demo` in **Mission file name** and click **Save new mission**.

The editor writes `data/missions/howtoc_demo.fit` and `data/missions/howtoc_demo.pak`. A mod can carry the same two files under `mods/<modId>/data/missions/`.

![The brush and tools windows after raising ground](../images/mission-editor-tools.jpg)

![The Objectives window with one objective added](../images/mission-editor-objectives.jpg)

## Check it worked

Close the editor. Reopen it with `mc2.exe --editor -mission howtoc_demo`. The hill and the tree are still there.

To play it, start the game with `mc2.exe -mission howtoc_demo`. The screenshot shows the hill from a low angle in play.

![The saved mission loaded in the game, hill in view](../images/mission-editor-playtest.jpg)

## Other recipes (from code reading, not performed)

- **New map:** use the new-mission entry in the Tools window and set a terrain size. I did not run it.
- **Paint terrain:** the brush list also holds texture and detail brushes. I only used Raise.
- **Units and buildings:** use the Place Tool the same way as the tree. The object list comes from the building catalog and the unit lists.

## Common mistakes

- Saving over a stock mission. Use **Save As** with a new name.
- Putting the `.fit` without the `.pak` next to it. Keep both files together.
- Starting the legacy MFC editor from an old install. Use the 0.1.2 launcher or `mc2.exe --editor`.

## Limits

- A new mission does not appear in the campaign. See [add-a-mission.md](../add-a-mission.md) and [add-a-campaign.md](../add-a-campaign.md).
- Some stock missions cannot be re-saved cleanly. Test the saved copy before you share it.
- The editor is credited to Methuselas in CREDITS.txt.

Back to the [editors index](README.md).
