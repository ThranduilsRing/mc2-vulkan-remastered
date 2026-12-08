# How do I use the debug panels and what do I send with a bug report?

Goal: open the in-game debug panels, save a camera bookmark and collect the files a bug report needs.

Status: **from code reading, not performed**, apart from the crash folder layout and the saved bookmark file format, which I saw in a scratch install. I did not drive the panels.

## You need

- The released game, 0.1.2 or later, running a mission.

## Panels and key chords

Press the chord while a mission is on screen.

| Chord | Opens |
|---|---|
| Ctrl+Shift+G | Graphics Options, plus the GPU Passes window (per-pass GPU milliseconds) |
| Ctrl+Shift+F | Renderer Features (a read-only table of switches, plus a scene debug view) |
| Ctrl+Shift+I | Object Inspector |
| Ctrl+Shift+P | Frame Inspector (per-pass time, draws, instances) |
| Ctrl+Shift+T | Tune Mode (Escape leaves it) |
| Ctrl+Shift+click | Picks the object under the cursor and feeds it to the Object Inspector |

The Object Inspector has a **Copy All** button. Paste its text into your report.

## Worked example: report a wrong object

1. Start the game with `set MC2_LOG=1`, then `mc2.exe >stderr.log 2>&1`.
2. Load the mission and move the camera to the problem.
3. Press Ctrl+Shift+I, then Ctrl+Shift+click the object.
4. Click **Copy All** and paste it into your report.
5. Use **Save Camera Bookmark** in the inspector. The game writes a JSON file to `saved_bookmarks/` in the game folder. It holds the mission name, camera position, rotation, projection and altitude. Keep at least two entries in the file, a file with one is skipped.

## Check it worked

The inspector window shows the object's name and fields, and `saved_bookmarks/` has a new file.

## Screenshots

Use a screenshot of the window with the panel visible. Include a low-angle view and a pulled-back view when the problem is about look, since the camera turns through 360 degrees and tilts from low to high.

## What to attach to a bug report

- `stderr.log` from a run with `MC2_LOG=1`.
- The newest folder under `crashes/`, if the game crashed (it holds the dump).
- The mission name and your bookmark file.
- The Object Inspector text.
- Your `options.cfg` (see [launcher-and-options.md](launcher-and-options.md)).
- Your GPU and driver version.
- For editor problems, `editor-stderr.log`.

## Common mistakes

- Pressing the chord on the main menu. The panels need a loaded mission.
- Sending a screenshot only. Attach the log as well.
- Leaving out your mod list.

## Limits

- The chords come from the project's debug notes. I did not confirm each panel opens in this release.
- The panels are read-only tools for diagnosis. They do not change saved files, except the bookmark file.

Back to the [editors index](README.md).
