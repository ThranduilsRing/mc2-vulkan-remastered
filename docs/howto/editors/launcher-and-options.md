# Change graphics options, go windowed, and find saves and logs

Most graphics settings, the display mode and the graphics card are set in the game's own **OPTIONS** screen. The same settings, and a few more, live in the text file `options.cfg` in the game folder. This page switches the game to a window both ways, lists the keys a modder uses, and says where the game keeps saves, logs and crash reports.

![The OPTIONS screen, GRAPHICS tab, with the Resolution, Video card and Display mode rows](../images/launcher-and-options.jpg)

*The picture is from an earlier build; current builds also have **Trees** and **UI scale** rows.*

## Requirements

| What | Detail |
|---|---|
| The game | Release 0.1.2 or later. |
| An editor | Any plain text editor, for `options.cfg`. |

## Concepts

- **`options.cfg`.** The game's settings file, in the game folder. If it is missing at start, the game copies `hiprefs.cfg` (or `minprefs.cfg`) to make it.
- **Line format.** Each line is a type letter, the key, `=` and the value, under the `[MechCommander2]` header. `b` is a true/false value, `l` a whole number, `f` a decimal number and `st` a text string in quotes.
- **The game writes the file.** It saves `options.cfg` when you accept the OPTIONS screen and when it closes, and it keeps lines it does not know.

| What | Where |
|---|---|
| Options | `options.cfg` in the game folder |
| Saves and user data | `%USERPROFILE%\.mechcommander2` |
| Crash reports | `crashes\crashpad` in the game folder |
| Log | `stderr.log`, made by the command in step 2 below |
| Editor log | `editor-stderr.log`, made by `run-editor.bat` |
| Camera bookmarks | `saved_bookmarks\` in the game folder (see [debug-tools.md](debug-tools.md)) |

## Using the tool

### 1. Go windowed from the OPTIONS screen

1. On the main menu, open **OPTIONS** and the **GRAPHICS** tab.
2. Set **Display mode** to **Windowed** and pick a **Resolution**. **Video card** lists every graphics card the game can use; a new choice is saved at once and takes effect the next time the game starts (with one card it only names it). **Monitor** picks the display the window opens on, also on the next start. On the CONTROLS page the **Gamepad** rows show the pad button for each action: click a row, then press the button to rebind it; **DEFAULT** puts them back. The AUDIO tab has **In background** (Play or Mute while the window is not focused) and **Output device** (applies after a restart).
3. Press **ACCEPT**. These two rows apply only then.

### 2. Or go windowed in `options.cfg`

1. Close the game. Copy `options.cfg` to `options.cfg.bak`.
2. Open `options.cfg`. Change `b FullScreen = TRUE` to `b FullScreen = FALSE`.
3. To set the size, add these lines under `[MechCommander2]` (or change them if they are there):

   ```
   l ResolutionX = 1600
   l ResolutionY = 900
   ```

4. Start the game from a Command Prompt in the game folder, with a log:

   ```
   set MC2_LOG=1
   mc2.exe >stderr.log 2>&1
   ```

### Keys a modder uses most

| Key | Type | Values | Shown in game as |
|---|---|---|---|
| `FullScreen` | `b` | `TRUE` or `FALSE` | **Display mode** |
| `ResolutionX`, `ResolutionY` | `l` | pixels | **Resolution** |
| `ResolutionPicked` | `b` | `TRUE` or `FALSE` | set when a size was chosen in Options; without it a stored 800x600 (the old default) or no size means desktop size |
| `Difficulty` | `l` | whole number | game difficulty |
| `UnlimitedAmmo` | `b` | `TRUE` or `FALSE` | ammo cheat |
| `ShadowQuality` | `l` | 0 to 2 | shadow detail |
| `TextureQuality` | `l` | -1 to 3 | texture size |
| `DrawDistance` | `l` | 0 to 3 | how far things draw |
| `RenderScale` | `f` | 0.5 to 1.0 | render resolution scale |
| `VSync` | `l` | 0 to 2 | sync mode |
| `FrameRateLimit` | `l` | 0 to 6 | frame cap steps |
| `UiScale`, `CursorSize` | `l` | 0 to 3 | interface and cursor size |
| `TextScale` | `l` | 0 to 4 | **Text size**: menu, options and ImGui panel text, 0 100% (default) to 4 200% in 25% steps |
| `IffPalette` | `l` | 0 to 3 | **Map colours**: tactical-map friend/foe colours, 0 Stock, 1 Deuteranopia, 2 Protanopia, 3 Tritanopia |
| `IffShapes` | `b` | `TRUE` or `FALSE` | **Map shapes**: diamond on enemy blips, bar under neutral ones (default `FALSE`) |
| `UpdatedTrees` | `b` | `TRUE` or `FALSE` | **Trees**: Classic (`FALSE`) or Remastered (`TRUE`) |
| `GroundGrass` | `b` | `TRUE` or `FALSE` | **Grass blades**: grass blades on grassy ground (applies on mission load) |
| `MenuStyle` | `l` | 0 to 2 | **Menu style**: Classic, Remastered clean or Remastered worn (applies after a restart) |
| `ReduceFlashes` | `b` | `TRUE` or `FALSE` | **ACCESSIBILITY > Reduce flashes**: explosion light and bright weapon flashes at about a third (`FALSE` ships) |
| `CursorOutline`, `ThickSelection` | `b` | `TRUE` or `FALSE` | **ACCESSIBILITY > High-contrast cursor**, **Thick selection** (`FALSE` ships) |
| `HealthBarSize` | `l` | 0 to 2 | **ACCESSIBILITY > Health bar size**: 100%, 150%, 200% (0 ships) |
| `MonoAudio` | `b` | `TRUE` or `FALSE` | **ACCESSIBILITY > Mono audio** (`FALSE` ships) |
| `UiSoundVolume` | `f` | 0.0 to 1.0 | **ACCESSIBILITY > UI sounds volume** (1.0 ships) |
| `KeyboardMenus` | `b` | `TRUE` or `FALSE` | **ACCESSIBILITY > Keyboard menus**: Tab/arrows + Enter in the front-end menus (`FALSE` ships) |
| `ScreenReader` | `b` | `TRUE` or `FALSE` | **ACCESSIBILITY > Speak focused item (prototype)**: logs `[A11Y_SPEAK]` with the keyboard-focused button's name; no speech yet (`FALSE` ships) |

## How it works

At start the game reads `options.cfg` once. The graphics keys are checked against the ranges above: a value outside its range, or of the wrong type, is refused and the setting keeps its previous value (with `MC2_LOG=1` set, the log says so). The OPTIONS screen and the **Graphics Options** debug panel (Ctrl+Shift+G, which needs `MC2_DEBUG_KEYS=1`; see [debug-tools.md](debug-tools.md)) change the same settings and write them back.

## Check it worked

The game opens in a window with a title bar, at the size you set. After a run with `MC2_LOG=1`, `stderr.log` exists in the game folder and holds the start-up lines.

TODO(screenshot): the game running windowed at 1600x900, title bar visible.

## Best practices

**Do**
- Close the game before you edit `options.cfg`, and keep a backup copy.
- Prefer the OPTIONS screen; it cannot write a bad line.

**Don't**
- Edit the file while the game runs: the game rewrites it when it closes.
- Drop the type letter. `FullScreen = FALSE` without the `b` is ignored.

**Debugging**
- A setting did not change: check the type letter and the range, then run with `MC2_LOG=1` and read `stderr.log`.
- The game will not start after an edit: put `options.cfg.bak` back, or delete `options.cfg` and the game makes a fresh one.
- No `stderr.log`: the Command Prompt was not in the game folder.

## Limits

- The release has no separate options launcher. `Mission Editor.exe` starts the game's editor (see [mission-editor.md](mission-editor.md)); start the game itself with `mc2.exe`.
- The game needs Vulkan. There is no OpenGL fallback.

## Verification

- Seen in an install: the `options.cfg` format, the seeding from `hiprefs.cfg`, and the file locations in the table.
- Seen in an earlier build: the OPTIONS > GRAPHICS screen (picture above).
- Read in code, not run: the windowed edit, the key ranges and the refusal of bad values.

## Related

- [debug-tools.md](debug-tools.md): the debug panels and what to put in a bug report
- [mission-editor.md](mission-editor.md): the in-game Mission Editor
- [Editors and tools index](README.md)
