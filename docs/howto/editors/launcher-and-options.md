# How do I change graphics options, go windowed, or find saves and logs?

Goal: edit `options.cfg` safely, and know where the game keeps saves, logs and crash reports.

Status: reading the real `options.cfg` and the file locations is **verified by doing** in a scratch install. Changing values and watching the game react is **from code reading, not performed**.

## You need

- The released game, 0.1.2 or later.
- A plain text editor.
- The game must be closed while you edit.

## Where things are

| What | Where |
|---|---|
| Options | `options.cfg` in the game folder |
| Saves and user data | `%USERPROFILE%/.mechcommander2` |
| Crash reports | `crashes/` in the game folder, one folder per crash |
| Log | `stderr.log`, made by the command below |
| Editor log | `editor-stderr.log`, made by `run-editor.bat` |
| Camera bookmarks | `saved_bookmarks/` in the game folder |

On first launch `hiprefs.cfg` seeds `options.cfg`, and the first resolution comes from your desktop.

## The file format

`options.cfg` is a text file. Each line is a type letter, the key, `=` and the value. `b` is a boolean, `l` an integer, `st` a string. All keys sit under `[MechCommander2]`:

```
[MechCommander2]
b Shadows = FALSE
b FullScreen = TRUE
l Difficulty = 1
```

The game keeps unknown lines when it saves the file, and it logs bad entries when `MC2_LOG=1` is set.

## Worked example: windowed mode and a log

1. Close the game. Copy `options.cfg` to `options.cfg.bak`.
2. Open `options.cfg`. Change `b FullScreen = TRUE` to `b FullScreen = FALSE`.
3. To set a size, add `l ResolutionX = 1600` and `l ResolutionY = 900` under `[MechCommander2]`. The game reads both keys.
4. Open Command Prompt in the game folder and run:

   ```
   set MC2_LOG=1
   mc2.exe >stderr.log 2>&1
   ```

Keys a modder will use most:

| Key | Values | Meaning |
|---|---|---|
| `FullScreen` | `TRUE`/`FALSE` | Full screen or windowed |
| `ResolutionX`, `ResolutionY` | integers | Window size |
| `Shadows` | boolean | Stock shadow switch |
| `Difficulty` | integer | Game difficulty |
| `UnlimitedAmmo` | boolean | Ammo cheat |
| `ShadowQuality` | 0 to 2 | Shadow detail |
| `TextureQuality` | -1 to 3 | Texture size |
| `DrawDistance` | 0 to 3 | How far things draw |
| `RenderScale` | 0.5 to 1.0 | Render resolution scale |
| `VSync` | 0 to 2 | Sync mode |
| `FrameRateLimit` | 0 to 6 | Frame cap steps |
| `UiScale`, `CursorSize` | 0 to 3 | Interface and cursor size |
| `UpdatedTrees` | boolean | Shown in game as **Trees**: Classic (false) or Remastered (true) |

Values outside the range are rejected or clamped. The same graphics settings are in game under the Graphics Options panel (Ctrl+Shift+G, see [debug-tools.md](debug-tools.md)).

To pick a graphics card, set the environment variable `MC2_VK_DEVICE` to part of its name, for example `set MC2_VK_DEVICE=2070`.

## The launcher

The release does not ship a separate options launcher. `Mission Editor.exe` is the only launcher exe, and it starts `mc2.exe --editor`. Start the game with `mc2.exe` or the `.bat` files in the folder.

## Check it worked

Start the game. A windowed game shows a window with a title bar. After a run with `MC2_LOG=1`, `stderr.log` exists and lists renderer lines. I did not capture a screenshot of a windowed run.

## Common mistakes

- Editing while the game runs. The game rewrites the file when it closes.
- Wrong type letter. `FullScreen = FALSE` without the `b` is ignored.
- Opening Command Prompt elsewhere. Run `mc2.exe` from the game folder.

## Limits

- Windowed mode can get stuck at 800x600 (open issue 49 in the release notes).
- Widescreen and ultrawide monitors can render distorted (open issue 45).
- No OpenGL fallback exists. The game needs Vulkan.

Back to the [editors index](README.md).
