# Use the debug panels and send a good bug report

The game has in-game debug panels, opened with Ctrl+Shift key chords: an Object Inspector, graphics and frame-time panels, and a camera bookmark you can save. This page picks an object, copies what the inspector says about it, saves a camera bookmark and lists the files a bug report needs.

TODO(screenshot): the Object Inspector after Ctrl+Shift+click on a building in mc2_01, showing **Copy All** and **Save Camera Bookmark**.

## Requirements

| What | Detail |
|---|---|
| The game | Release 0.1.2 or later, with a mission loaded. |
| A Command Prompt | For the logged run (see [the starting notes](../README.md)). |

## Concepts

- **Chords.** Each panel opens with a Ctrl+Shift chord while a mission is on screen. The chords work only when the game starts with `MC2_DEBUG_KEYS=1` (or `MC2_DEV=1`); otherwise they do nothing.
- **Picking.** Ctrl+Shift+click selects the object under the cursor; the Object Inspector then shows its fields.
- **Camera bookmark.** A small JSON file with the mission name and the camera's position, rotation, projection and altitude, so someone else can look from the same place.

| Chord | Opens |
|---|---|
| Ctrl+Shift+I | Object Inspector |
| Ctrl+Shift+click | Picks the object under the cursor for the Object Inspector |
| Ctrl+Shift+G | Graphics Options, plus the GPU Passes window (GPU time per pass) |
| Ctrl+Shift+F | Renderer Features (a read-only table of switches, plus a scene debug view) |
| Ctrl+Shift+P | Frame Inspector (time, draws and instances per pass) |
| Ctrl+Shift+T | Tune Mode (Escape leaves it) |

## Using the tool

1. Start the game with a log, from a Command Prompt in the game folder:

   ```
   set MC2_LOG=1
   set MC2_DEBUG_KEYS=1
   mc2.exe >stderr.log 2>&1
   ```

2. Load the mission and move the camera to the problem.
3. Press Ctrl+Shift+I, then Ctrl+Shift+click the object.
4. Click **Copy All** and paste the text into your report. The button appears once an object is picked.
5. Click **Save Camera Bookmark**. The inspector shows `wrote: saved_bookmarks/<mission>_saved_<time>.json`.

## How it works

The Object Inspector reads the picked object from the renderer's own records, so its text names the mesh, material, level of detail and draw path the game actually used. The bookmark goes to `saved_bookmarks\` in the game folder, or to the folder named by the environment variable `MC2_BOOKMARK_SAVE_DIR` (read only with `MC2_DEV=1`). The game writes two identical entries in each file, because a bookmark file with only one entry is skipped by the tools that replay it.

## Check it worked

The inspector shows the object's kind, world position and mesh fields, and `saved_bookmarks\` holds a new `.json` file.

## Best practices

**Do**
- Attach the log as well as a screenshot.
- For a problem with looks, add a low-angle view and a pulled-back view as well as the close one: the camera turns all the way round and tilts from low to high, and many problems show only at some angles.
- Name your mods, and say whether the problem happens with them all switched off.

**Don't**
- Send a screenshot alone.
- Edit a saved bookmark down to one entry.

**Debugging**
- Nothing opens: start the game with `MC2_DEBUG_KEYS=1` (or `MC2_DEV=1`), click the game window so it has the keyboard, and make sure a mission is loaded.
- **Copy All** or **Save Camera Bookmark** is missing: pick an object first.

### What to attach to a bug report

- `stderr.log` from a run with `MC2_LOG=1`.
- The newest crash report under `crashes\crashpad\`, if the game crashed.
- The mission name and your bookmark file.
- The Object Inspector text.
- Your `options.cfg` (see [launcher-and-options.md](launcher-and-options.md)).
- Your graphics card and driver version.
- For editor problems, `editor-stderr.log`.

## Limits

- The panels are for looking. They change no saved files, apart from the bookmark file and the settings you change in Graphics Options.

## Verification

- Seen in an install: the crash folder layout and the bookmark file format.
- Read in code, not run: the chords, picking, **Copy All**, **Save Camera Bookmark** and the bookmark folder.

## Related

- [launcher-and-options.md](launcher-and-options.md): `options.cfg`, saves and log locations
- [Editors and tools index](README.md)
